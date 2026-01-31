/* SPDX-License-Identifier: Apache-2.0 */
/*
 * bxCAN CAN1 (RM0090 s32), local shim: repo 1's drivers/can is empty at the
 * pinned commit. 500 kbit/s from APB1 = 42 MHz: BRP 6, BS1 11 tq, BS2 2 tq,
 * SJW 1 (sample point 85.7 %), BTR = 0x001A0005 (00-index contract). TXFP = 1
 * so frames sharing an ID leave in order (ISO-TP needs it). ABOM = 1:
 * automatic bus-off recovery (SB-ISO-08). One 32-bit ID-list filter bank
 * passes exactly the physical request ID and 0x7DF into FIFO 0; the FIFO 0
 * message-pending interrupt moves frames into a 32-frame ring (SB-ISO-07).
 */
#include "bm_gpio.h"
#include "bm_regs.h"
#include "hal.h"

/* repo 1 marks its calls warn_unused_result; a (void) cast does not
 * silence GCC, so results that are deliberately ignored go through this. */
#define HAL_IGNORE(x)                                                                              \
    do {                                                                                           \
        bm_err_t ign_ = (x);                                                                       \
        (void)ign_;                                                                                \
    } while (0)

#define RCC_APB1ENR_CAN1EN (1u << 25)
#define CAN1_RX0_IRQN      20u
#define NVIC_ISER0         (*(volatile uint32_t *)0xE000E100u)
#define RING               32u

static can_frame_t g_ring[RING];
static volatile uint32_t g_head, g_tail;
static volatile uint32_t g_overruns, g_busoff;
static bool g_was_off;

void CAN1_RX0_IRQHandler(void);
void CAN1_RX0_IRQHandler(void)
{
    while ((BM_RD(BM_CAN1->RF0R) & BM_CAN_RFR_FMP_Msk) != 0u) {
        uint32_t rir = BM_RD(BM_CAN1->RX[0].RIR);
        uint32_t next = (g_head + 1u) % RING;
        if (next == g_tail) {
            g_overruns++; /* software ring full */
        } else {
            can_frame_t *f = &g_ring[g_head];
            f->id = ((rir & BM_CAN_TIR_IDE) != 0u) ? (rir >> 3) : (rir >> 21);
            f->dlc = (uint8_t)(BM_RD(BM_CAN1->RX[0].RDTR) & 0x0Fu);
            uint32_t lo = BM_RD(BM_CAN1->RX[0].RDLR);
            uint32_t hi = BM_RD(BM_CAN1->RX[0].RDHR);
            for (uint32_t i = 0u; i < 4u; i++) {
                f->data[i] = (uint8_t)(lo >> (8u * i));
                f->data[4u + i] = (uint8_t)(hi >> (8u * i));
            }
            g_head = next;
        }
        BM_SET(BM_CAN1->RF0R, BM_CAN_RFR_RFOM);
    }
    if ((BM_RD(BM_CAN1->RF0R) & BM_CAN_RFR_FOVR) != 0u) {
        g_overruns++; /* hardware FIFO overrun */
        BM_WR(BM_CAN1->RF0R, BM_CAN_RFR_FOVR);
    }
}

static int can_send(void *ctx, const can_frame_t *f)
{
    (void)ctx;
    uint32_t tsr = BM_RD(BM_CAN1->TSR);
    for (uint32_t mb = 0u; mb < 3u; mb++) {
        if ((tsr & (BM_CAN_TSR_TME0 << mb)) != 0u) {
            uint32_t lo = 0u;
            uint32_t hi = 0u;
            for (uint32_t i = 0u; i < 4u; i++) {
                lo |= (uint32_t)f->data[i] << (8u * i);
                hi |= (uint32_t)f->data[4u + i] << (8u * i);
            }
            BM_WR(BM_CAN1->TX[mb].TDTR, f->dlc);
            BM_WR(BM_CAN1->TX[mb].TDLR, lo);
            BM_WR(BM_CAN1->TX[mb].TDHR, hi);
            BM_WR(BM_CAN1->TX[mb].TIR, (f->id << 21) | BM_CAN_TIR_TXRQ);
            return 0;
        }
    }
    return -1; /* all three mailboxes busy */
}

static const can_if_t k_can = {can_send, NULL};

const can_if_t *hal_can_if(void)
{
    return &k_can;
}

void hal_can_start(uint32_t rx_id, uint32_t func_id)
{
    BM_SET(BM_RCC->APB1ENR, RCC_APB1ENR_CAN1EN);
    bm_gpio_port_clock(BM_PORT_D);
    for (uint8_t pin = 0u; pin <= 1u; pin++) {
        bm_gpio_cfg_t c = {
            BM_PORT_D, pin, BM_GPIO_MODE_AF, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_HIGH, BM_GPIO_PULL_UP,
            9u,        1u};
        HAL_IGNORE(bm_gpio_config(&c));
    }
    BM_CLR(BM_CAN1->MCR, BM_CAN_MCR_SLEEP);
    BM_SET(BM_CAN1->MCR, BM_CAN_MCR_INRQ);
    for (uint32_t i = 0u; (i < 100000u) && ((BM_RD(BM_CAN1->MSR) & BM_CAN_MSR_INAK) == 0u); i++) {
    }
    BM_SET(BM_CAN1->MCR, BM_CAN_MCR_TXFP | BM_CAN_MCR_ABOM);
    BM_WR(BM_CAN1->BTR, 0x001A0005u);
    BM_SET(BM_CAN1->FMR, BM_CAN_FMR_FINIT);
    BM_CLR(BM_CAN1->FA1R, 1u);
    BM_SET(BM_CAN1->FM1R, 1u);  /* identifier list */
    BM_SET(BM_CAN1->FS1R, 1u);  /* 32-bit scale */
    BM_CLR(BM_CAN1->FFA1R, 1u); /* FIFO 0 */
    BM_WR(BM_CAN1->FILTER[0].FR1, rx_id << 21);
    BM_WR(BM_CAN1->FILTER[0].FR2, func_id << 21);
    BM_SET(BM_CAN1->FA1R, 1u);
    BM_CLR(BM_CAN1->FMR, BM_CAN_FMR_FINIT);
    BM_CLR(BM_CAN1->MCR, BM_CAN_MCR_INRQ);
    for (uint32_t i = 0u; (i < 100000u) && ((BM_RD(BM_CAN1->MSR) & BM_CAN_MSR_INAK) != 0u); i++) {
    }
    BM_SET(BM_CAN1->IER, BM_CAN_IER_FMPIE0 | BM_CAN_IER_FOVIE0);
    NVIC_ISER0 = 1u << CAN1_RX0_IRQN;
}

bool hal_can_rx(can_frame_t *f)
{
    bool off = (BM_RD(BM_CAN1->ESR) & BM_CAN_ESR_BOFF) != 0u;
    if (off && !g_was_off) {
        g_busoff++;
    }
    g_was_off = off;
    if (g_tail == g_head) {
        return false;
    }
    *f = g_ring[g_tail];
    g_tail = (g_tail + 1u) % RING;
    return true;
}

uint32_t hal_can_overruns(void)
{
    return g_overruns;
}

uint32_t hal_can_busoff(void)
{
    return g_busoff;
}

bool hal_can_tx_idle(void)
{
    uint32_t all = BM_CAN_TSR_TME0 | (BM_CAN_TSR_TME0 << 1) | (BM_CAN_TSR_TME0 << 2);
    return (BM_RD(BM_CAN1->TSR) & all) == all;
}
