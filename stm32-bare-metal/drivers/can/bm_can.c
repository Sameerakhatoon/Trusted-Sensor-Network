/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_can.h"

#include <string.h>

#include "bm_clock.h"
#include "bm_cpu.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"

#define MODE_TIMEOUT_US 20000U /* leaving init needs 11 recessive bits */

static bm_can_frame_t s_txq[BM_CAN_TXQ_LEN];
static volatile uint32_t s_txq_head;
static volatile uint32_t s_txq_tail;
static bm_can_frame_t s_rxq[BM_CAN_RXQ_LEN];
static uint8_t s_rxq_fmi[BM_CAN_RXQ_LEN];
static volatile uint32_t s_rxq_head;
static volatile uint32_t s_rxq_tail;
static bm_can_stats_t s_stats;
static volatile bm_can_state_t s_state;
static volatile bool s_bus_off;
static uint32_t s_backoff_left;
static uint32_t s_bus_off_count;
static bool s_abom;

bm_err_t bm_can_timing(uint32_t clk_hz, uint32_t bitrate, uint16_t sp_permille, bm_can_timing_t *out)
{
    if ((bitrate == 0U) || (out == NULL) || (sp_permille >= 1000U)) {
        return BM_ERR_BADARG;
    }
    bool found = false;
    uint32_t best_err = 0xFFFFFFFFUL;
    for (uint32_t brp = 1U; brp <= 1024U; brp++) {
        if ((clk_hz % (bitrate * brp)) != 0U) {
            continue;
        }
        const uint32_t tq = clk_hz / (bitrate * brp);
        if ((tq < 8U) || (tq > 25U)) {
            continue;
        }
        for (uint32_t bs2 = 1U; bs2 <= 8U; bs2++) {
            const uint32_t bs1 = tq - 1U - bs2;
            if ((bs1 < 1U) || (bs1 > 16U)) {
                continue;
            }
            const uint32_t sp = ((1U + bs1) * 1000U) / tq;
            const uint32_t err = (sp > sp_permille) ? (sp - sp_permille) : (sp_permille - sp);
            if (!found || (err < best_err) || ((err == best_err) && (tq > (1U + out->bs1 + out->bs2)))) {
                found = true;
                best_err = err;
                out->brp = (uint16_t)brp;
                out->bs1 = (uint8_t)bs1;
                out->bs2 = (uint8_t)bs2;
                out->sjw = 1U;
                out->sp_permille = (uint16_t)sp;
            }
        }
    }
    if (!found) {
        return BM_ERR_RANGE;
    }
    /* BTR fields hold value minus one (RM0090 CAN_BTR). */
    out->btr = ((uint32_t)out->brp - 1U) | (((uint32_t)out->bs1 - 1U) << 16) | (((uint32_t)out->bs2 - 1U) << 20) |
               (((uint32_t)out->sjw - 1U) << 24);
    return BM_OK;
}

bm_can_state_t bm_can_state_from_esr(uint32_t esr)
{
    if ((esr & BM_CAN_ESR_BOFF) != 0U) {
        return BM_CAN_BUS_OFF;
    }
    if ((esr & BM_CAN_ESR_EPVF) != 0U) {
        return BM_CAN_ERR_PASSIVE;
    }
    if ((esr & BM_CAN_ESR_EWGF) != 0U) {
        return BM_CAN_ERR_WARNING;
    }
    return BM_CAN_ERR_ACTIVE;
}

uint32_t bm_can_backoff_ms(uint32_t n)
{
    uint32_t ms = 100U;
    for (uint32_t i = 0U; (i < n) && (ms < 3200U); i++) {
        ms *= 2U;
    }
    return (ms > 3200U) ? 3200U : ms;
}

void bm_can_filter_regs(const bm_can_filter_t *f, uint32_t *fr1, uint32_t *fr2)
{
    /* 32-bit filter layout: STID[31:21] EXID[20:3] IDE[2] RTR[1]. The mask
     * also compares IDE so standard and extended frames do not alias. */
    if (f->ide) {
        *fr1 = ((f->id & 0x1FFFFFFFUL) << 3) | BM_CAN_TIR_IDE;
        *fr2 = ((f->mask & 0x1FFFFFFFUL) << 3) | BM_CAN_TIR_IDE;
    } else {
        *fr1 = (f->id & 0x7FFUL) << 21;
        *fr2 = ((f->mask & 0x7FFUL) << 21) | BM_CAN_TIR_IDE;
    }
}

void bm_can_set_auto_bus_off(bool abom)
{
    s_abom = abom;
}

static bm_err_t enter_init(void)
{
    BM_CLR(BM_CAN1->MCR, BM_CAN_MCR_SLEEP);
    if (bm_wait_reg(&BM_CAN1->MSR, BM_CAN_MSR_SLAK, 0U, MODE_TIMEOUT_US) != BM_OK) {
        return BM_ERR_TIMEOUT;
    }
    BM_SET(BM_CAN1->MCR, BM_CAN_MCR_INRQ);
    return bm_wait_reg(&BM_CAN1->MSR, BM_CAN_MSR_INAK, BM_CAN_MSR_INAK, MODE_TIMEOUT_US);
}

static bm_err_t leave_init(void)
{
    BM_CLR(BM_CAN1->MCR, BM_CAN_MCR_INRQ);
    /* Needs 11 consecutive recessive bits: with the RX pin floating low this
     * never completes, which the bounded wait turns into BM_ERR_TIMEOUT
     * (FI-CAN-03). */
    return bm_wait_reg(&BM_CAN1->MSR, BM_CAN_MSR_INAK, 0U, MODE_TIMEOUT_US);
}

bm_err_t bm_can_init(uint32_t bitrate, bm_can_mode_t mode, const bm_can_filter_t *filters, size_t n_filters)
{
    if ((n_filters > BM_CAN_MAX_FILTERS) || ((filters == NULL) && (n_filters > 0U))) {
        return BM_ERR_BADARG;
    }
    bm_can_timing_t t;
    bm_err_t err = bm_can_timing(bm_clock_hz(BM_CLK_PCLK1), bitrate, 875U, &t);
    if (err != BM_OK) {
        return err;
    }
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_CAN1EN);
    (void)memset(&s_stats, 0, sizeof s_stats);
    s_txq_head = s_txq_tail = 0U;
    s_rxq_head = s_rxq_tail = 0U;
    s_state = BM_CAN_ERR_ACTIVE;
    s_bus_off = false;
    s_bus_off_count = 0U;

    err = enter_init();
    if (err != BM_OK) {
        return err;
    }
    uint32_t mcr = BM_CAN_MCR_INRQ | BM_CAN_MCR_TXFP | BM_CAN_MCR_RFLM; /* NART = 0, TTCM = 0 */
    if (s_abom) {
        mcr |= BM_CAN_MCR_ABOM;
    }
    BM_WR(BM_CAN1->MCR, mcr);
    uint32_t btr = t.btr;
    if ((mode == BM_CAN_MODE_LOOPBACK) || (mode == BM_CAN_MODE_SILENT_LOOPBACK)) {
        btr |= BM_CAN_BTR_LBKM;
    }
    if ((mode == BM_CAN_MODE_SILENT) || (mode == BM_CAN_MODE_SILENT_LOOPBACK)) {
        btr |= BM_CAN_BTR_SILM;
    }
    BM_WR(BM_CAN1->BTR, btr);

    /* Filters live in CAN1's register block and are shared with CAN2:
     * CAN2SB = 14 gives CAN1 banks 0 to 13 (BM-CAN-06). */
    BM_SET(BM_CAN1->FMR, BM_CAN_FMR_FINIT);
    BM_MOD(BM_CAN1->FMR, BM_CAN_FMR_CAN2SB_Msk, BM_FIELD(14U, BM_CAN_FMR_CAN2SB_Pos));
    BM_WR(BM_CAN1->FA1R, 0U);
    uint32_t fs = 0U;
    uint32_t ffa = 0U;
    uint32_t fa = 0U;
    for (size_t i = 0U; i < n_filters; i++) {
        uint32_t fr1;
        uint32_t fr2;
        bm_can_filter_regs(&filters[i], &fr1, &fr2);
        BM_WR(BM_CAN1->FILTER[i].FR1, fr1);
        BM_WR(BM_CAN1->FILTER[i].FR2, fr2);
        fs |= BM_BIT(i);
        if (filters[i].fifo != 0U) {
            ffa |= BM_BIT(i);
        }
        fa |= BM_BIT(i);
    }
    BM_WR(BM_CAN1->FM1R, 0U); /* mask mode */
    BM_WR(BM_CAN1->FS1R, fs); /* 32-bit scale */
    BM_WR(BM_CAN1->FFA1R, ffa);
    BM_WR(BM_CAN1->FA1R, fa);
    BM_CLR(BM_CAN1->FMR, BM_CAN_FMR_FINIT);

    BM_WR(BM_CAN1->IER, BM_CAN_IER_TMEIE | BM_CAN_IER_FMPIE0 | BM_CAN_IER_FMPIE1 | BM_CAN_IER_FOVIE0 |
                            BM_CAN_IER_FOVIE1 | BM_CAN_IER_FFIE0 | BM_CAN_IER_FFIE1 | BM_CAN_IER_EWGIE |
                            BM_CAN_IER_EPVIE | BM_CAN_IER_BOFIE | BM_CAN_IER_ERRIE);
    err = leave_init();
    if (err != BM_OK) {
        return err;
    }
    err = bm_nvic_enable(BM_IRQ_CAN1_SCE, BM_PRIO_CAN1_SCE);
    if (err == BM_OK) {
        err = bm_nvic_enable_rtos(BM_IRQ_CAN1_RX0, BM_PRIO_CAN1_RX);
    }
    if (err == BM_OK) {
        err = bm_nvic_enable_rtos(BM_IRQ_CAN1_RX1, BM_PRIO_CAN1_RX);
    }
    if (err == BM_OK) {
        err = bm_nvic_enable_rtos(BM_IRQ_CAN1_TX, BM_PRIO_CAN1_TX);
    }
    return err;
}

static void load_mailbox(uint32_t mb, const bm_can_frame_t *f)
{
    bm_can_txmb_t *m = &BM_CAN1->TX[mb];
    const uint32_t tir = f->ide ? (((f->id & 0x1FFFFFFFUL) << 3) | BM_CAN_TIR_IDE) : ((f->id & 0x7FFUL) << 21);
    BM_WR(m->TIR, tir | (f->rtr ? BM_CAN_TIR_RTR : 0U));
    BM_WR(m->TDTR, (uint32_t)(f->dlc & 0x0FU));
    BM_WR(m->TDLR, (uint32_t)f->data[0] | ((uint32_t)f->data[1] << 8) | ((uint32_t)f->data[2] << 16) |
                       ((uint32_t)f->data[3] << 24));
    BM_WR(m->TDHR, (uint32_t)f->data[4] | ((uint32_t)f->data[5] << 8) | ((uint32_t)f->data[6] << 16) |
                       ((uint32_t)f->data[7] << 24));
    BM_SET(m->TIR, BM_CAN_TIR_TXRQ);
    s_stats.tx_frames++;
}

/* Move queued frames into empty mailboxes, oldest first. TXFP = 1 sends the
 * mailboxes in request order, so the queue order is the wire order. */
static void refill(void)
{
    while (s_txq_tail != s_txq_head) {
        const uint32_t tsr = BM_RD(BM_CAN1->TSR);
        uint32_t mb = 3U;
        for (uint32_t i = 0U; i < 3U; i++) {
            if ((tsr & (BM_CAN_TSR_TME0 << i)) != 0U) {
                mb = i;
                break;
            }
        }
        if (mb == 3U) {
            return;
        }
        load_mailbox(mb, &s_txq[s_txq_tail % BM_CAN_TXQ_LEN]);
        s_txq_tail++;
    }
}

bm_err_t bm_can_send(const bm_can_frame_t *f)
{
    if ((f == NULL) || (f->dlc > 8U) || (f->ide ? (f->id > 0x1FFFFFFFUL) : (f->id > 0x7FFUL))) {
        return BM_ERR_BADARG;
    }
    if (s_bus_off) {
        return BM_ERR_STATE; /* bus-off: no new frames until recovery */
    }
    const uint32_t prev = bm_crit_enter();
    if ((s_txq_head - s_txq_tail) >= BM_CAN_TXQ_LEN) {
        s_stats.tx_queue_full++;
        bm_crit_exit(prev);
        return BM_ERR_NOSPACE;
    }
    s_txq[s_txq_head % BM_CAN_TXQ_LEN] = *f;
    s_txq_head++;
    refill();
    bm_crit_exit(prev);
    return BM_OK;
}

uint32_t bm_can_tx_pending(void)
{
    return s_txq_head - s_txq_tail;
}

void bm_can_tx_isr(void)
{
    const uint32_t tsr = BM_RD(BM_CAN1->TSR);
    uint32_t clear = 0U;
    for (uint32_t i = 0U; i < 3U; i++) {
        const uint32_t shift = 8U * i;
        if ((tsr & (BM_CAN_TSR_RQCP0 << shift)) != 0U) {
            if ((tsr & (BM_CAN_TSR_TERR0 << shift)) != 0U) {
                s_stats.tx_errors++;
            }
            if ((tsr & (BM_CAN_TSR_ALST0 << shift)) != 0U) {
                s_stats.arb_lost++;
            }
            clear |= BM_CAN_TSR_RQCP0 << shift; /* writing RQCP clears TXOK, ALST, TERR too */
        }
    }
    if (clear != 0U) {
        BM_WR(BM_CAN1->TSR, clear);
    }
    refill();
}

void bm_can_rx_isr(uint8_t fifo)
{
    volatile uint32_t *rfr = (fifo == 0U) ? &BM_CAN1->RF0R : &BM_CAN1->RF1R;
    bm_can_rxfifo_t *rx = &BM_CAN1->RX[fifo & 1U];
    uint32_t r = bm_reg_read(rfr);
    if ((r & BM_CAN_RFR_FOVR) != 0U) {
        s_stats.fifo_overruns++;
        bm_reg_write(rfr, BM_CAN_RFR_FOVR);
    }
    if ((r & BM_CAN_RFR_FULL) != 0U) {
        s_stats.fifo_full++;
        bm_reg_write(rfr, BM_CAN_RFR_FULL);
    }
    while ((bm_reg_read(rfr) & BM_CAN_RFR_FMP_Msk) != 0U) {
        const uint32_t rir = BM_RD(rx->RIR);
        const uint32_t rdtr = BM_RD(rx->RDTR);
        const uint32_t lo = BM_RD(rx->RDLR);
        const uint32_t hi = BM_RD(rx->RDHR);
        if ((s_rxq_head - s_rxq_tail) < BM_CAN_RXQ_LEN) {
            bm_can_frame_t *f = &s_rxq[s_rxq_head % BM_CAN_RXQ_LEN];
            f->ide = (rir & BM_CAN_TIR_IDE) != 0U;
            f->rtr = (rir & BM_CAN_TIR_RTR) != 0U;
            f->id = f->ide ? (rir >> 3) : (rir >> 21);
            f->dlc = (uint8_t)(rdtr & 0x0FU);
            for (uint32_t k = 0U; k < 4U; k++) {
                f->data[k] = (uint8_t)(lo >> (8U * k));
                f->data[4U + k] = (uint8_t)(hi >> (8U * k));
            }
            s_rxq_fmi[s_rxq_head % BM_CAN_RXQ_LEN] = (uint8_t)((rdtr >> 8) & 0xFFU);
            s_rxq_head++;
            s_stats.rx_fifo[fifo & 1U]++;
        } else {
            s_stats.rx_dropped++;
        }
        bm_reg_write(rfr, BM_CAN_RFR_RFOM); /* release the FIFO slot */
    }
}

bool bm_can_receive(bm_can_frame_t *f, uint8_t *fmi)
{
    if (s_rxq_tail == s_rxq_head) {
        return false;
    }
    const uint32_t i = s_rxq_tail % BM_CAN_RXQ_LEN;
    *f = s_rxq[i];
    if (fmi != NULL) {
        *fmi = s_rxq_fmi[i];
    }
    bm_dmb();
    s_rxq_tail++;
    return true;
}

void bm_can_sce_isr(void)
{
    const uint32_t esr = BM_RD(BM_CAN1->ESR);
    const bm_can_state_t ns = bm_can_state_from_esr(esr);
    if (ns != s_state) {
        if (ns == BM_CAN_ERR_WARNING) {
            s_stats.to_warning++;
        } else if (ns == BM_CAN_ERR_PASSIVE) {
            s_stats.to_passive++;
        } else if (ns == BM_CAN_BUS_OFF) {
            s_stats.to_bus_off++;
        } else {
            /* back to error active */
        }
        s_state = ns;
    }
    s_stats.tec = (uint8_t)(esr >> BM_CAN_ESR_TEC_Pos);
    s_stats.rec = (uint8_t)(esr >> BM_CAN_ESR_REC_Pos);
    s_stats.lec = (uint8_t)((esr >> BM_CAN_ESR_LEC_Pos) & 7U);
    s_stats.state = (uint8_t)ns;
    if ((ns == BM_CAN_BUS_OFF) && !s_bus_off && !s_abom) {
        /* Stop queuing and start the back-off; recovery runs from the tick.
         * This handler only sets flags (priority 4, no RTOS calls). */
        s_bus_off = true;
        s_backoff_left = bm_can_backoff_ms(s_bus_off_count);
        s_bus_off_count++;
    }
    BM_WR(BM_CAN1->MSR, BM_BIT(2)); /* clear ERRI by writing 1 */
}

void bm_can_tick(uint32_t now_ms)
{
    (void)now_ms;
    if (!s_bus_off || (s_backoff_left == 0U)) {
        return;
    }
    s_backoff_left--;
    if (s_backoff_left == 0U) {
        /* Request init and leave it again: the controller then waits for
         * 128 occurrences of 11 recessive bits before it rejoins (RM0090
         * bxCAN bus-off recovery). */
        if ((enter_init() == BM_OK) && (leave_init() == BM_OK)) {
            s_stats.recoveries++;
            s_bus_off = false;
            s_state = bm_can_state_from_esr(BM_RD(BM_CAN1->ESR));
            refill();
        } else {
            s_backoff_left = bm_can_backoff_ms(s_bus_off_count);
        }
    }
}

bm_can_state_t bm_can_state(void)
{
    return s_state;
}

void bm_can_get_stats(bm_can_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}

void CAN1_TX_IRQHandler(void);
void CAN1_RX0_IRQHandler(void);
void CAN1_RX1_IRQHandler(void);
void CAN1_SCE_IRQHandler(void);

void CAN1_TX_IRQHandler(void)
{
    bm_can_tx_isr();
    bm_dsb();
}

void CAN1_RX0_IRQHandler(void)
{
    bm_can_rx_isr(0U);
    bm_dsb();
}

void CAN1_RX1_IRQHandler(void)
{
    bm_can_rx_isr(1U);
    bm_dsb();
}

void CAN1_SCE_IRQHandler(void)
{
    bm_can_sce_isr();
    bm_dsb();
}
