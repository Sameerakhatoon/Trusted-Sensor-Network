/* SPDX-License-Identifier: Apache-2.0 */
/* UT-CAN-01 to UT-CAN-04: bit timing, the init register image, the TX
 * queue and RX ring, and the error state machine with bus-off back-off.
 * The bxCAN fake acknowledges INRQ through INAK, empties mailboxes on
 * request and releases RX FIFO slots on RFOM. */
#include <string.h>

#include "unity.h"

#include "bm_can.h"
#include "bm_clock.h"
#include "bm_regs.h"
#include "test_support.h"

#define CAN(o)  (BM_CAN1_BASE + (o))
#define MCR     CAN(0x000U)
#define MSR     CAN(0x004U)
#define TSR     CAN(0x008U)
#define RF0R    CAN(0x00CU)
#define ESR     CAN(0x018U)
#define BTR     CAN(0x01CU)
#define TIR(n)  CAN(0x180U + 0x10U * (n))
#define TDLR(n) CAN(0x188U + 0x10U * (n))
#define RIR0    CAN(0x1B0U)
#define RDTR0   CAN(0x1B4U)
#define FMR     CAN(0x200U)
#define FS1R    CAN(0x20CU)
#define FA1R    CAN(0x21CU)
#define FR1(n)  CAN(0x240U + 8U * (n))

static uint32_t s_rx_left;
static uint32_t s_tsr; /* TSR mirror: a write hook sees the value already stored */

static void tsr_set(uint32_t v)
{
    s_tsr = v;
    bm_fake_put(TSR, v);
}
static bool s_auto_empty; /* mailboxes complete as soon as requested */

static void can_hook(uint32_t addr, uint32_t value)
{
    bm_test_basic_write_hook(addr, value);
    if (addr == MCR) {
        bm_fake_put(MSR, ((value & BM_CAN_MCR_INRQ) != 0U) ? BM_CAN_MSR_INAK : 0U);
    } else if ((addr == TIR(0)) || (addr == TIR(1)) || (addr == TIR(2))) {
        const uint32_t mb = (addr - TIR(0)) / 0x10U;
        if (((value & BM_CAN_TIR_TXRQ) != 0U) && !s_auto_empty) {
            tsr_set(s_tsr & ~(BM_CAN_TSR_TME0 << mb));
        }
    } else if (addr == TSR) {
        tsr_set(s_tsr & ~value & ~0x00FFFFFFUL); /* rc_w1 status bits */
    } else if (addr == RF0R) {
        if ((value & BM_CAN_RFR_RFOM) != 0U) {
            s_rx_left = (s_rx_left > 0U) ? (s_rx_left - 1U) : 0U;
            bm_fake_put(RF0R, (s_rx_left > 0U) ? 1U : 0U);
        } else {
            bm_fake_put(RF0R, bm_fake_get(RF0R) & ~value); /* FOVR, FULL: write 1 to clear */
        }
    } else {
        /* plain memory */
    }
}

void setUp(void)
{
    bm_test_reset();
    TEST_ASSERT_EQUAL(BM_CLK_OK, bm_clock_init()); /* PCLK1 42 MHz */
    bm_fake_set_write_hook(can_hook);
    tsr_set(BM_CAN_TSR_TME0 | (BM_CAN_TSR_TME0 << 1) | (BM_CAN_TSR_TME0 << 2));
    s_rx_left = 0U;
    s_auto_empty = false;
}

void tearDown(void)
{
}

/* UT-CAN-01: 42 MHz, target 87.5 percent. */
static void test_UT_CAN_01_timing(void)
{
    bm_can_timing_t t;
    TEST_ASSERT_EQUAL(BM_OK, bm_can_timing(42000000UL, 500000UL, 875U, &t));
    TEST_ASSERT_EQUAL_UINT16(6U, t.brp);
    TEST_ASSERT_EQUAL_UINT8(11U, t.bs1);
    TEST_ASSERT_EQUAL_UINT8(2U, t.bs2);
    TEST_ASSERT_EQUAL_UINT8(1U, t.sjw);
    TEST_ASSERT_EQUAL_UINT16(857U, t.sp_permille);
    TEST_ASSERT_EQUAL_HEX32(0x001A0005UL, t.btr);
    /* 250 and 125 kbit/s divide into 8 quanta, so 87.5 percent is exact:
     * 1 + 6 + 1 with BRP 21 at 250 kbit/s. */
    TEST_ASSERT_EQUAL(BM_OK, bm_can_timing(42000000UL, 250000UL, 875U, &t));
    TEST_ASSERT_EQUAL_UINT16(21U, t.brp);
    TEST_ASSERT_EQUAL_UINT8(6U, t.bs1);
    TEST_ASSERT_EQUAL_UINT8(1U, t.bs2);
    TEST_ASSERT_EQUAL_UINT16(875U, t.sp_permille);
    /* 125 kbit/s: 1 + 6 + 1 (BRP 42) and 1 + 13 + 2 (BRP 21) are both
     * 87.5 percent; ties go to more quanta. */
    TEST_ASSERT_EQUAL(BM_OK, bm_can_timing(42000000UL, 125000UL, 875U, &t));
    TEST_ASSERT_EQUAL_UINT16(21U, t.brp);
    TEST_ASSERT_EQUAL_UINT8(13U, t.bs1);
    TEST_ASSERT_EQUAL_UINT8(2U, t.bs2);
    TEST_ASSERT_EQUAL_UINT16(875U, t.sp_permille);
    /* every result is a legal configuration that hits the bit rate */
    const uint32_t rates[] = {1000000UL, 500000UL, 250000UL, 125000UL, 100000UL, 50000UL};
    for (size_t i = 0; i < sizeof rates / sizeof rates[0]; i++) {
        if (bm_can_timing(42000000UL, rates[i], 875U, &t) == BM_OK) {
            TEST_ASSERT_TRUE(t.bs1 >= 1U && t.bs1 <= 16U && t.bs2 >= 1U && t.bs2 <= 8U);
            TEST_ASSERT_EQUAL_UINT32(42000000UL, (uint32_t)t.brp * (1U + t.bs1 + t.bs2) * rates[i]);
        }
    }
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_can_timing(42000000UL, 0U, 875U, &t));
}

/* UT-CAN-05 (BM-CAN-03): the calculator's argument checks, a clock and bit
 * rate with no legal segment split, the sample point approached from above
 * and below, the tie rule at an equal quantum count, and a bit rate whose
 * BRP product does not fit in 32 bits. */
static void test_UT_CAN_05_timing_limits(void)
{
    bm_can_timing_t t;
    memset(&t, 0, sizeof t);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_can_timing(42000000UL, 500000UL, 875U, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_can_timing(42000000UL, 500000UL, 1000U, &t));
    /* 1 MHz at 500 kbit/s is 2 quanta per bit: below the 8 quanta minimum
     * for every BRP. */
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_can_timing(1000000UL, 500000UL, 875U, &t));
    /* 1 kbit/s from 42 MHz needs BRP 1680 or more for 25 quanta: above the
     * 10-bit BRP field. */
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_can_timing(42000000UL, 1000UL, 875U, &t));
    /* At 1 Mbit/s from 42 MHz the bit is 21 quanta (BRP 2, sample points
     * 61.9 to 80.9 percent) or 14 quanta (BRP 3, 42.8 to 92.8 percent).
     * A 50.0 percent target is met exactly with 14 quanta, 1 + 6 + 7. */
    TEST_ASSERT_EQUAL(BM_OK, bm_can_timing(42000000UL, 1000000UL, 500U, &t));
    TEST_ASSERT_EQUAL_UINT16(3U, t.brp);
    TEST_ASSERT_EQUAL_UINT8(6U, t.bs1);
    TEST_ASSERT_EQUAL_UINT8(7U, t.bs2);
    TEST_ASSERT_EQUAL_UINT16(500U, t.sp_permille);
    TEST_ASSERT_EQUAL_HEX32(0x00650002UL, t.btr);
    /* A 99.9 percent target gets the latest legal point, BS2 at its 1 tq
     * minimum: 13 / 14 = 92.8 percent, ahead of 17 / 21 = 80.9 percent. */
    TEST_ASSERT_EQUAL(BM_OK, bm_can_timing(42000000UL, 1000000UL, 999U, &t));
    TEST_ASSERT_EQUAL_UINT16(3U, t.brp);
    TEST_ASSERT_EQUAL_UINT8(12U, t.bs1);
    TEST_ASSERT_EQUAL_UINT8(1U, t.bs2);
    TEST_ASSERT_EQUAL_UINT16(928U, t.sp_permille);
    TEST_ASSERT_EQUAL_HEX32(0x000B0002UL, t.btr);
    /* 10 MHz at 1 Mbit/s: 10 quanta, 90.0 and 80.0 percent are both 50
     * from 85.0. At an equal quantum count the first found (BS2 1) stays. */
    TEST_ASSERT_EQUAL(BM_OK, bm_can_timing(10000000UL, 1000000UL, 850U, &t));
    TEST_ASSERT_EQUAL_UINT16(1U, t.brp);
    TEST_ASSERT_EQUAL_UINT8(8U, t.bs1);
    TEST_ASSERT_EQUAL_UINT8(1U, t.bs2);
    TEST_ASSERT_EQUAL_UINT16(900U, t.sp_permille);
    TEST_ASSERT_EQUAL_HEX32(0x00070000UL, t.btr);
    /* 2^22 bit/s x BRP 1024 is 2^32: computed in 32 bits the divisor wraps
     * to zero. There is no legal timing, so the answer is a range error. */
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_can_timing(42000000UL, 4194304UL, 875U, &t));
}

/* UT-CAN-02: MCR bits, BTR, filters under FINIT with CAN2SB = 14. */
static void test_UT_CAN_02_init_image(void)
{
    const bm_can_filter_t f[2] = {{0x123U, 0x7FFU, false, 0U}, {0x1ABCDE0U, 0x1FFFFFF0U, true, 1U}};
    TEST_ASSERT_EQUAL(BM_OK, bm_can_init(500000UL, BM_CAN_MODE_NORMAL, f, 2U));
    const long m = bm_fake_log_find(0, MCR, BM_CAN_MCR_TXFP, BM_CAN_MCR_TXFP);
    TEST_ASSERT_TRUE(m >= 0);
    const uint32_t mcr = bm_fake_log((size_t)m)->value;
    TEST_ASSERT_TRUE(mcr & BM_CAN_MCR_RFLM);
    TEST_ASSERT_FALSE(mcr & BM_CAN_MCR_TTCM);
    TEST_ASSERT_FALSE(mcr & BM_CAN_MCR_NART);
    TEST_ASSERT_FALSE(mcr & BM_CAN_MCR_ABOM);
    TEST_ASSERT_EQUAL_HEX32(0x001A0005UL, bm_fake_get(BTR));
    const long finit_on = bm_fake_log_find(0, FMR, BM_CAN_FMR_FINIT, BM_CAN_FMR_FINIT);
    const long fr = bm_fake_log_find(0, FR1(1), 0, 0);
    const long finit_off = bm_fake_log_find((size_t)finit_on + 1U, FMR, BM_CAN_FMR_FINIT, 0U);
    TEST_ASSERT_TRUE(finit_on >= 0 && fr > finit_on && finit_off > fr);
    TEST_ASSERT_EQUAL_UINT32(14U, (bm_fake_get(FMR) & BM_CAN_FMR_CAN2SB_Msk) >> BM_CAN_FMR_CAN2SB_Pos);
    TEST_ASSERT_EQUAL_HEX32(0x123UL << 21, bm_fake_get(FR1(0)));
    TEST_ASSERT_EQUAL_HEX32((0x1ABCDE0UL << 3) | BM_CAN_TIR_IDE, bm_fake_get(FR1(1)));
    TEST_ASSERT_EQUAL_HEX32(0x3U, bm_fake_get(FS1R));
    TEST_ASSERT_EQUAL_HEX32(0x3U, bm_fake_get(FA1R));
    TEST_ASSERT_EQUAL_HEX32(0x2U, bm_fake_get(CAN(0x214U))); /* FFA1R: bank 1 to FIFO 1 */
    TEST_ASSERT_FALSE(bm_fake_get(MCR) & BM_CAN_MCR_INRQ);   /* left init mode */
    /* silent loopback sets LBKM and SILM */
    TEST_ASSERT_EQUAL(BM_OK, bm_can_init(500000UL, BM_CAN_MODE_SILENT_LOOPBACK, f, 2U));
    TEST_ASSERT_EQUAL_HEX32(0x001A0005UL | BM_CAN_BTR_LBKM | BM_CAN_BTR_SILM, bm_fake_get(BTR));
    /* leaving init never completes (no recessive bits): bounded timeout */
    bm_fake_set_write_hook(bm_test_basic_write_hook);
    bm_fake_put(MSR, BM_CAN_MSR_INAK);
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_can_init(500000UL, BM_CAN_MODE_NORMAL, f, 2U));
}

/* UT-CAN-03: frames with equal IDs leave in request order; queue full is
 * NOSPACE; a full RX ring drops and counts. */
static void test_UT_CAN_03_queues(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_can_init(500000UL, BM_CAN_MODE_NORMAL, NULL, 0U));
    bm_fake_log_clear();
    for (uint8_t i = 0U; i < 6U; i++) {
        bm_can_frame_t fr = {0x7E0U, false, false, 1U, {i}};
        TEST_ASSERT_EQUAL(BM_OK, bm_can_send(&fr));
    }
    TEST_ASSERT_EQUAL_UINT32(3U, bm_can_tx_pending());
    /* mailboxes 0, 1, 2 hold frames 0, 1, 2 */
    for (uint32_t mb = 0U; mb < 3U; mb++) {
        TEST_ASSERT_EQUAL_UINT32(mb, bm_fake_get(TDLR(mb)) & 0xFFU);
    }
    /* complete them in order and check the next frames follow */
    for (uint32_t k = 0U; k < 3U; k++) {
        tsr_set(s_tsr | ((BM_CAN_TSR_RQCP0 | BM_CAN_TSR_TXOK0) << (8U * k)) | (BM_CAN_TSR_TME0 << k));
        bm_can_tx_isr();
        TEST_ASSERT_EQUAL_UINT32(3U + k, bm_fake_get(TDLR(k)) & 0xFFU);
    }
    TEST_ASSERT_EQUAL_UINT32(0U, bm_can_tx_pending());
    /* every TDLR write is in order 0..5 */
    uint32_t expect = 0U;
    for (size_t i = 0; i < bm_fake_log_count(); i++) {
        const bm_fake_write_t *w = bm_fake_log(i);
        if ((w->addr == TDLR(0)) || (w->addr == TDLR(1)) || (w->addr == TDLR(2))) {
            TEST_ASSERT_EQUAL_UINT32(expect, w->value & 0xFFU);
            expect++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(6U, expect);

    /* queue full: mailboxes busy, 32 queued, the 33rd refused */
    for (uint32_t i = 0U; i < BM_CAN_TXQ_LEN; i++) {
        bm_can_frame_t fr = {0x100U, false, false, 0U, {0}};
        TEST_ASSERT_EQUAL(BM_OK, bm_can_send(&fr));
    }
    bm_can_frame_t fr = {0x100U, false, false, 0U, {0}};
    TEST_ASSERT_EQUAL(BM_ERR_NOSPACE, bm_can_send(&fr));
    bm_can_frame_t bad = {0x800U, false, false, 0U, {0}};
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_can_send(&bad));

    /* RX: 70 frames waiting in FIFO 0, ring holds 64 */
    s_rx_left = 70U;
    bm_fake_put(RF0R, 1U);
    bm_fake_put(RIR0, 0x321UL << 21);
    bm_fake_put(RDTR0, 2U | (5U << 8));
    bm_can_rx_isr(0U);
    bm_can_stats_t st;
    bm_can_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(64U, st.rx_fifo[0]);
    TEST_ASSERT_EQUAL_UINT32(6U, st.rx_dropped);
    bm_can_frame_t got;
    uint8_t fmi = 0U;
    TEST_ASSERT_TRUE(bm_can_receive(&got, &fmi));
    TEST_ASSERT_EQUAL_UINT32(0x321U, got.id);
    TEST_ASSERT_EQUAL_UINT8(2U, got.dlc);
    TEST_ASSERT_EQUAL_UINT8(5U, fmi);
}

/* UT-CAN-04: states from ESR, bus-off back-off and recovery. */
static void test_UT_CAN_04_error_states(void)
{
    TEST_ASSERT_EQUAL(BM_CAN_ERR_ACTIVE, bm_can_state_from_esr(0U));
    TEST_ASSERT_EQUAL(BM_CAN_ERR_WARNING, bm_can_state_from_esr(BM_CAN_ESR_EWGF | (96UL << 16)));
    TEST_ASSERT_EQUAL(BM_CAN_ERR_PASSIVE, bm_can_state_from_esr(BM_CAN_ESR_EWGF | BM_CAN_ESR_EPVF));
    TEST_ASSERT_EQUAL(BM_CAN_BUS_OFF, bm_can_state_from_esr(BM_CAN_ESR_EPVF | BM_CAN_ESR_BOFF));
    const uint32_t expect_ms[] = {100U, 200U, 400U, 800U, 1600U, 3200U, 3200U};
    for (uint32_t n = 0U; n < 7U; n++) {
        TEST_ASSERT_EQUAL_UINT32(expect_ms[n], bm_can_backoff_ms(n));
    }

    TEST_ASSERT_EQUAL(BM_OK, bm_can_init(500000UL, BM_CAN_MODE_NORMAL, NULL, 0U));
    bm_fake_put(ESR, BM_CAN_ESR_EWGF | (100UL << 16));
    bm_can_sce_isr();
    TEST_ASSERT_EQUAL(BM_CAN_ERR_WARNING, bm_can_state());
    bm_fake_put(ESR, BM_CAN_ESR_EWGF | BM_CAN_ESR_EPVF | (128UL << 16) | (3UL << 4));
    bm_can_sce_isr();
    TEST_ASSERT_EQUAL(BM_CAN_ERR_PASSIVE, bm_can_state());
    bm_fake_put(ESR, BM_CAN_ESR_EWGF | BM_CAN_ESR_EPVF | BM_CAN_ESR_BOFF | (255UL << 16));
    bm_can_sce_isr();
    TEST_ASSERT_EQUAL(BM_CAN_BUS_OFF, bm_can_state());
    bm_can_frame_t fr = {0x10U, false, false, 0U, {0}};
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bm_can_send(&fr)); /* no queuing while bus-off */
    /* 99 ticks: still waiting; the 100th runs the recovery */
    bm_fake_put(ESR, 0U);
    for (uint32_t i = 0U; i < 99U; i++) {
        bm_can_tick(i);
    }
    bm_can_stats_t st;
    bm_can_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(0U, st.recoveries);
    bm_can_tick(99U);
    bm_can_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(1U, st.recoveries);
    TEST_ASSERT_EQUAL_UINT32(1U, st.to_bus_off);
    TEST_ASSERT_EQUAL_UINT32(1U, st.to_passive);
    TEST_ASSERT_EQUAL_UINT32(1U, st.to_warning);
    TEST_ASSERT_EQUAL(BM_CAN_ERR_ACTIVE, bm_can_state());
    TEST_ASSERT_EQUAL(BM_OK, bm_can_send(&fr));
    /* a second bus-off waits 200 ms */
    bm_fake_put(ESR, BM_CAN_ESR_BOFF);
    bm_can_sce_isr();
    for (uint32_t i = 0U; i < 199U; i++) {
        bm_can_tick(i);
    }
    bm_can_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(1U, st.recoveries);
    bm_fake_put(ESR, 0U);
    bm_can_tick(200U);
    bm_can_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(2U, st.recoveries);
}

static uint32_t s_hook_calls;
static uint32_t s_hook_pending[8];
static uint8_t s_hook_fifo;
static uint32_t s_hook_fmp_at_call; /* FIFO 0 frames still pending when the hook ran */
static void *s_hook_ctx;

static void rx_hook(uint8_t fifo, uint32_t pending, void *ctx)
{
    if (s_hook_calls < 8U) {
        s_hook_pending[s_hook_calls] = pending;
    }
    s_hook_calls++;
    s_hook_fifo = fifo;
    s_hook_ctx = ctx;
    s_hook_fmp_at_call = bm_fake_get(RF0R) & BM_CAN_RFR_FMP_Msk;
}

static void rx_entry(uint32_t frames)
{
    s_rx_left = frames;
    bm_fake_put(RF0R, (frames > 0U) ? 1U : 0U);
    bm_fake_put(RIR0, 0x123UL << 21);
    bm_fake_put(RDTR0, 1U | (1U << 8));
    bm_can_rx_isr(0U);
}

/* UT-CAN-06 (BM-CAN-08, repo 3 RX hook): one call per RX interrupt entry,
 * after every frame of the entry is in the ring and its FIFO slot released;
 * pending counts the ring, or is BM_CAN_RXQ_LEN when frames were dropped in
 * that entry; no hook, no call and the same behaviour; fmi maps back to the
 * filter that matched, per FIFO. */
static void test_UT_CAN_06_rx_hook(void)
{
    static const bm_can_filter_t f[4] = {{0x100U, 0x7FFU, false, 0U},
                                         {0x200U, 0x7FFU, false, 1U},
                                         {0x300U, 0x7FFU, false, 0U},
                                         {0x400U, 0x7FFU, false, 1U}};
    s_hook_calls = 0U;
    static int ctx_tag;
    bm_can_set_rx_hook(rx_hook, &ctx_tag);
    TEST_ASSERT_EQUAL(BM_OK, bm_can_init(500000UL, BM_CAN_MODE_NORMAL, f, 4U));

    /* fmi is numbered per FIFO in the order the filters were passed */
    TEST_ASSERT_EQUAL_INT(0, bm_can_filter_index(0U, 0U));
    TEST_ASSERT_EQUAL_INT(2, bm_can_filter_index(0U, 1U));
    TEST_ASSERT_EQUAL_INT(1, bm_can_filter_index(1U, 0U));
    TEST_ASSERT_EQUAL_INT(3, bm_can_filter_index(1U, 1U));
    TEST_ASSERT_EQUAL_INT(-1, bm_can_filter_index(1U, 2U));
    TEST_ASSERT_EQUAL_INT(-1, bm_can_filter_index(0U, 2U));

    /* three frames in one entry: one call, after all three are in the ring */
    rx_entry(3U);
    TEST_ASSERT_EQUAL_UINT32(1U, s_hook_calls);
    TEST_ASSERT_EQUAL_UINT32(3U, s_hook_pending[0]);
    TEST_ASSERT_EQUAL_UINT8(0U, s_hook_fifo);
    TEST_ASSERT_EQUAL_PTR(&ctx_tag, s_hook_ctx);
    TEST_ASSERT_EQUAL_UINT32(0U, s_hook_fmp_at_call); /* every slot released first */

    /* the frames the hook announced are there, with FIFO and fmi */
    bm_can_frame_t got;
    uint8_t fmi = 0xFFU;
    uint8_t fifo = 0xFFU;
    TEST_ASSERT_TRUE(bm_can_receive_ex(&got, &fmi, &fifo));
    TEST_ASSERT_EQUAL_UINT32(0x123U, got.id);
    TEST_ASSERT_EQUAL_UINT8(1U, fmi);
    TEST_ASSERT_EQUAL_UINT8(0U, fifo);
    TEST_ASSERT_EQUAL_INT(2, bm_can_filter_index(fifo, fmi));
    TEST_ASSERT_EQUAL_UINT32(1U, s_hook_calls); /* receiving never calls the hook */

    /* an entry with nothing new still calls once, with the current count */
    rx_entry(0U);
    TEST_ASSERT_EQUAL_UINT32(2U, s_hook_calls);
    TEST_ASSERT_EQUAL_UINT32(2U, s_hook_pending[1]);

    /* fill the ring: 62 more fit, 8 are dropped in this entry */
    rx_entry(70U);
    TEST_ASSERT_EQUAL_UINT32(3U, s_hook_calls);
    TEST_ASSERT_EQUAL_UINT32(BM_CAN_RXQ_LEN, s_hook_pending[2]);
    bm_can_stats_t st;
    bm_can_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(8U, st.rx_dropped);

    /* drain two; an entry with one frame, no drop: the plain count again */
    TEST_ASSERT_TRUE(bm_can_receive(&got, NULL));
    TEST_ASSERT_TRUE(bm_can_receive(&got, NULL));
    rx_entry(1U);
    TEST_ASSERT_EQUAL_UINT32(4U, s_hook_calls);
    TEST_ASSERT_EQUAL_UINT32(BM_CAN_RXQ_LEN - 1U, s_hook_pending[3]);

    /* a hardware overrun alone only counts fifo_overruns */
    bm_fake_put(RF0R, BM_CAN_RFR_FOVR);
    bm_can_rx_isr(0U);
    bm_can_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(1U, st.fifo_overruns);
    TEST_ASSERT_EQUAL_UINT32(8U, st.rx_dropped);
    TEST_ASSERT_EQUAL_UINT32(BM_CAN_RXQ_LEN - 1U, s_hook_pending[4]);

    /* NULL disables it; the driver behaves as without a hook */
    bm_can_set_rx_hook(NULL, NULL);
    TEST_ASSERT_EQUAL(BM_OK, bm_can_init(500000UL, BM_CAN_MODE_NORMAL, f, 4U));
    const uint32_t calls = s_hook_calls;
    rx_entry(2U);
    TEST_ASSERT_EQUAL_UINT32(calls, s_hook_calls);
    bm_can_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(2U, st.rx_fifo[0]);
    TEST_ASSERT_TRUE(bm_can_receive(&got, &fmi));
    TEST_ASSERT_EQUAL_UINT8(1U, fmi);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_CAN_01_timing);
    RUN_TEST(test_UT_CAN_05_timing_limits);
    RUN_TEST(test_UT_CAN_02_init_image);
    RUN_TEST(test_UT_CAN_03_queues);
    RUN_TEST(test_UT_CAN_04_error_states);
    RUN_TEST(test_UT_CAN_06_rx_hook);
    return UNITY_END();
}
