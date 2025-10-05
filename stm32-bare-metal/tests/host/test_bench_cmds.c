/* SPDX-License-Identifier: Apache-2.0 */
/* Bench TEST_RUN commands (apps/test_agent/bench_cmds.c) on the register
 * fakes: for every command a wrong argument length is BM_ERR_BADARG with
 * an empty reply, and a valid call reaches its handler and gives the
 * documented reply length (tests/hil/README.md). Commands that only read or
 * write registers have their reply values checked against the fakes.
 *
 * Interrupts never fire here, so commands that wait for them end on their
 * deadlines: every register read and every WFI advances the time base by
 * 1 ms, and each cycle-counter read by 1 ms worth of cycles. */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "bench_cmds.h"
#include "bm_bkp_map.h"
#include "bm_clock.h"
#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_log.h"
#include "bm_proto.h"
#include "bm_regs.h"
#include "bm_sup.h"
#include "bm_time.h"
#include "bme280.h"
#include "regs_fake.h"
#include "test_support.h"

extern volatile uint32_t g_bm_time_ms;

/* ---- stand-ins for the app-level symbols bench_cmds.c uses ---- */

uint8_t g_bm_app_rtc_src;
static uint32_t s_restores;
static uint32_t s_prints;
static bool s_blocked;

void bm_app_print(const char *fmt, ...)
{
    (void)fmt;
    s_prints++;
}

const bme280_t *bm_periph_bme(void)
{
    return NULL; /* no sensor on the host */
}

void bm_periph_block_checkin(bool block)
{
    s_blocked = block;
}

bm_err_t bm_test_agent_exti_restore(void)
{
    s_restores++;
    return BM_OK;
}

/* ---- fakes that move time ---- */

static void read_hook(uint32_t addr, uint32_t *value)
{
    (void)addr;
    (void)value;
    g_bm_time_ms++;
}

static void wfi_hook(void)
{
    g_bm_time_ms++;
}

#define GPIOE_BASE   (BM_GPIOA_BASE + (4U * BM_GPIO_STRIDE))
#define GPIOE_MODER  (GPIOE_BASE + 0x00U)
#define GPIOE_BSRR   (GPIOE_BASE + 0x18U)
#define CAN1_ESR     (BM_CAN1_BASE + 0x18U)
#define RTC_TR       (BM_RTC_BASE + 0x00U)
#define RTC_ISR      (BM_RTC_BASE + 0x0CU)
#define RTC_BKP(n)   (BM_RTC_BASE + 0x50U + (4U * (n)))
#define RCC_CFGR     (BM_RCC_BASE + 0x08U)
#define RCC_AHB1ENR  (BM_RCC_BASE + 0x30U)
#define RCC_APB1ENR  (BM_RCC_BASE + 0x40U)
#define RCC_APB2ENR  (BM_RCC_BASE + 0x44U)
#define DBGMCU_CR    (BM_DBGMCU_BASE + 0x04U)
#define FLASH_SR     (BM_FLASHIF_BASE + 0x0CU)
#define BKPSRAM_TEST (BM_BKPSRAM_BASE_ADDR + BM_BKPSRAM_TEST_OFF)
#define ITM_PORT1    0xE0000004UL
#define ITM_TER      0xE0000E00UL
#define ITM_TCR      0xE0000E80UL
#define FPU_FPCCR    0xE000EF34UL

void setUp(void)
{
    bm_test_reset();
    (void)bm_clock_init();
    g_fake_cyccnt_step = 168000U; /* 1 ms per cycle-counter read at 168 MHz */
    bm_fake_set_read_hook(read_hook);
    g_fake_wfi_hook = wfi_hook;
}

void tearDown(void)
{
}

static uint8_t s_r[BM_PROTO_MAX_BODY];

/* TEST_RUN body: the id, then args. */
static bm_err_t run(uint8_t id, const uint8_t *args, size_t n, size_t *rl)
{
    uint8_t b[16];
    TEST_ASSERT_TRUE(n < sizeof b);
    b[0] = id;
    if (n > 0U) {
        memcpy(&b[1], args, n);
    }
    memset(s_r, 0xEE, sizeof s_r);
    return bm_bench_test_run(id, b, n + 1U, s_r, rl);
}

static void le32(uint8_t *p, uint32_t v)
{
    bm_put_le32(p, v);
}

typedef struct {
    uint8_t id;
    uint8_t n;     /* argument bytes of the valid call */
    uint8_t a[8];  /* the valid call's arguments */
    uint8_t reply; /* documented reply length */
} call_t;

/* One valid call per command, with arguments that keep the host run short. */
static const call_t s_calls[] = {
    {BM_TR_BOOT_TRACE, 1, {1}, 0},
    {BM_TR_MCO1, 1, {1}, 0},
    {BM_TR_GPIO_TOGGLE_STRESS, 4, {4, 0, 0, 0}, 12},
    {BM_TR_GPIO_LOCK_PROBE, 0, {0}, 8},
    {BM_TR_GPIO_RECONFIG_LEDS, 4, {1, 0, 0, 0}, 0},
    {BM_TR_EXTI_LOOP_COUNT, 8, {0xE8, 0x03, 0, 0, 5, 0, 0, 0}, 12},
    {BM_TR_IRQ_LATENCY, 5, {2, 0, 0, 0, 1}, 8},
    {BM_TR_TIME_PULSE, 8, {2, 0, 0, 0, 2, 0, 0, 0}, 0},
    {BM_TR_DELAY_PULSE, 8, {1, 0, 0, 0, 2, 0, 0, 0}, 0},
    {BM_TR_DMA_M2M_64K, 0, {0}, 13},
    {BM_TR_DMA_TEIF, 0, {0}, 7},
    {BM_TR_UART_SET_BAUD, 4, {0x00, 0xC2, 0x01, 0x00}, 0}, /* 115200 */
    {BM_TR_UART_ECHO, 4, {16, 0, 0, 0}, 0},
    {BM_TR_UART_RX_LATENCY, 1, {1}, 20},
    {BM_TR_LOG_RING_TEAR, 0, {0}, 0},
    {BM_TR_LOG_TEXT_VS_TOKEN, 4, {2, 0, 0, 0}, 12},
    {BM_TR_LOG_SWO, 1, {0}, 0},
    {BM_TR_I2C_SPEED, 1, {0}, 0},
    {BM_TR_I2C_SOAK, 5, {1, 0, 0, 0, 0x76}, 8},
    {BM_TR_BME_STREAM, 1, {0}, 0},
    {BM_TR_BME_CYCLES, 0, {0}, 24},
    {BM_TR_CAN_BITRATE, 4, {0x20, 0xA1, 0x07, 0x00}, 0}, /* 500000 */
    {BM_TR_CAN_ESR, 0, {0}, 4},
    {BM_TR_CAN_REINIT, 1, {1}, 0},
    {BM_TR_IC_STATUS, 0, {0}, 5},
    {BM_TR_CRC_BUSY, 0, {0}, 5},
    {BM_TR_FLASH_INJECT, 1, {1}, 5},
    {BM_TR_IWDG_TIMEOUT_TRACE, 5, {4, 0, 0, 0, 0}, 0},
    {BM_TR_IWDG_RELOAD_STOP, 4, {1, 0, 0, 0}, 4},
    {BM_TR_SUP_BREADCRUMB, 0, {0}, 8},
    {BM_TR_RTC_LOCK_CHECK, 0, {0}, 13},
    {BM_TR_RTC_CONFIG, 2, {2, 0}, 0},
    {BM_TR_BKPSRAM_PATTERN, 1, {2}, 8},
    {BM_TR_PWR_AUDIT, 0, {0}, 52},
    {BM_TR_RUN_HOLD, 4, {0, 0, 0, 0}, 0},
    {BM_TR_SLEEP_HOLD, 4, {1, 0, 0, 0}, 0},
    {BM_TR_STOP_HOLD, 7, {1, 0, 0, 0, 0, 0, 1}, 1},
    {BM_TR_FPU_LATENCY, 0, {0}, 32},
};
#define N_CALLS (sizeof s_calls / sizeof s_calls[0])

static void test_bench_ids_29_to_66_all_served(void)
{
    TEST_ASSERT_EQUAL(38, N_CALLS);
    for (uint32_t id = 0U; id < 256U; id++) {
        const bool want = (id >= 29U) && (id <= 66U);
        TEST_ASSERT_EQUAL_MESSAGE(want, bm_bench_serves((uint8_t)id), "bench id range");
    }
    for (size_t i = 0U; i < N_CALLS; i++) {
        size_t args = 99U;
        size_t reply = 99U;
        TEST_ASSERT_TRUE(bm_bench_lengths(s_calls[i].id, &args, &reply));
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(s_calls[i].n, args, "argument length");
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(s_calls[i].reply, reply, "reply length");
    }
}

static void test_bench_not_served_is_unsupported(void)
{
    size_t rl = 7U;
    TEST_ASSERT_EQUAL(BM_ERR_UNSUPPORTED, run(28U, NULL, 0U, &rl));
    TEST_ASSERT_EQUAL_UINT32(0U, rl);
    TEST_ASSERT_EQUAL(BM_ERR_UNSUPPORTED, run(67U, NULL, 0U, &rl));
    TEST_ASSERT_EQUAL(BM_ERR_UNSUPPORTED, run(19U, NULL, 0U, &rl));
}

static void test_bench_wrong_argument_length_is_badarg(void)
{
    uint8_t args[9] = {0};
    for (size_t i = 0U; i < N_CALLS; i++) {
        const call_t *c = &s_calls[i];
        size_t rl = 7U;
        memcpy(args, c->a, sizeof c->a);
        TEST_ASSERT_EQUAL_MESSAGE(BM_ERR_BADARG, run(c->id, args, c->n + 1U, &rl), "one byte too many");
        TEST_ASSERT_EQUAL_UINT32(0U, rl);
        if (c->n > 0U) {
            rl = 7U;
            TEST_ASSERT_EQUAL_MESSAGE(BM_ERR_BADARG, run(c->id, args, c->n - 1U, &rl), "one byte short");
            TEST_ASSERT_EQUAL_UINT32(0U, rl);
        }
    }
    /* No body at all after the TEST_RUN id handling. */
    size_t rl = 7U;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_bench_test_run(BM_TR_CAN_ESR, s_r, 0U, s_r, &rl));
}

static void test_bench_valid_calls_reach_handler_with_reply_length(void)
{
    for (size_t i = 0U; i < N_CALLS; i++) {
        const call_t *c = &s_calls[i];
        setUp();
        size_t rl = 99U;
        const bm_err_t err = run(c->id, c->a, c->n, &rl);
        char msg[48];
        (void)snprintf(msg, sizeof msg, "TEST_RUN id %u", (unsigned)c->id);
        TEST_ASSERT_TRUE_MESSAGE(err != BM_ERR_UNSUPPORTED, msg);
        TEST_ASSERT_TRUE_MESSAGE(err != BM_ERR_BADARG, msg);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(c->reply, rl, msg);
    }
}

static void test_bench_argument_values_checked(void)
{
    size_t rl = 99U;
    const uint8_t two = 2U;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, run(BM_TR_BOOT_TRACE, &two, 1U, &rl));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, run(BM_TR_I2C_SPEED, &two, 1U, &rl));
    const uint8_t zero = 0U;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, run(BM_TR_FLASH_INJECT, &zero, 1U, &rl));
    const uint8_t five = 5U;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, run(BM_TR_BKPSRAM_PATTERN, &five, 1U, &rl));
    const uint8_t lat[5] = {10, 0, 0, 0, 3}; /* mode 3 */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, run(BM_TR_IRQ_LATENCY, lat, 5U, &rl));
    const uint8_t src[2] = {3, 0}; /* no such RTC source */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, run(BM_TR_RTC_CONFIG, src, 2U, &rl));
    uint8_t baud[4];
    le32(baud, 300U); /* USARTDIV x 16 does not fit BRR's 16 bits at 42 MHz */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, run(BM_TR_UART_SET_BAUD, baud, 4U, &rl));
    uint8_t hold[4];
    le32(hold, 3601U);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, run(BM_TR_RUN_HOLD, hold, 4U, &rl));
    TEST_ASSERT_EQUAL_UINT32(0U, rl);
}

static void test_bench_can_esr_reads_register(void)
{
    bm_fake_put(CAN1_ESR, 0x7F5A0035UL);
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_CAN_ESR, NULL, 0U, &rl));
    TEST_ASSERT_EQUAL_UINT32(4U, rl);
    TEST_ASSERT_EQUAL_HEX32(0x7F5A0035UL, bm_get_le32(s_r));
}

static void test_bench_pwr_audit_reads_registers(void)
{
    for (uint32_t p = 0U; p < 9U; p++) {
        bm_fake_put(BM_GPIOA_BASE + (p * BM_GPIO_STRIDE), 0xFFFF0000UL | p);
    }
    bm_fake_put(RCC_AHB1ENR, 0x00100017UL);
    bm_fake_put(RCC_APB1ENR, 0x12260001UL);
    bm_fake_put(RCC_APB2ENR, 0x00005100UL);
    bm_fake_put(DBGMCU_CR, 0x00000007UL);
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_PWR_AUDIT, NULL, 0U, &rl));
    TEST_ASSERT_EQUAL_UINT32(52U, rl);
    for (uint32_t p = 0U; p < 9U; p++) {
        TEST_ASSERT_EQUAL_HEX32(0xFFFF0000UL | p, bm_get_le32(&s_r[p * 4U]));
    }
    TEST_ASSERT_EQUAL_HEX32(0x00100017UL, bm_get_le32(&s_r[36]));
    TEST_ASSERT_EQUAL_HEX32(0x12260001UL, bm_get_le32(&s_r[40]));
    TEST_ASSERT_EQUAL_HEX32(0x00005100UL, bm_get_le32(&s_r[44]));
    TEST_ASSERT_EQUAL_HEX32(0x00000007UL, bm_get_le32(&s_r[48]));
}

static void test_bench_gpio_lock_probe_restores_unlocked_pin(void)
{
    /* PE10 output (01). The fake has no lock, so the write lands and the
     * command must put MODER back. */
    const uint32_t moder = 0x00154000UL;
    bm_fake_put(GPIOE_MODER, moder);
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_GPIO_LOCK_PROBE, NULL, 0U, &rl));
    TEST_ASSERT_EQUAL_UINT32(8U, rl);
    TEST_ASSERT_EQUAL_HEX32(moder, bm_get_le32(s_r));
    TEST_ASSERT_EQUAL_HEX32(moder ^ (1UL << 20), bm_get_le32(&s_r[4]));
    TEST_ASSERT_EQUAL_HEX32(moder, bm_fake_get(GPIOE_MODER));
}

static void test_bench_rtc_lock_check_reports_registers(void)
{
    bm_fake_put(RTC_TR, 0x00123456UL);
    bm_fake_put(RTC_ISR, 0x00000037UL); /* INITF clear */
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_RTC_LOCK_CHECK, NULL, 0U, &rl));
    TEST_ASSERT_EQUAL_UINT32(13U, rl);
    TEST_ASSERT_EQUAL_UINT8(0U, s_r[0]);
    TEST_ASSERT_EQUAL_HEX32(0x00123456UL, bm_get_le32(&s_r[1]));
    TEST_ASSERT_EQUAL_HEX32(0x00023456UL, bm_get_le32(&s_r[5]));
    /* The fake has no write protection: the write shows in TR after. */
    TEST_ASSERT_EQUAL_HEX32(0x00023456UL, bm_get_le32(&s_r[9]));
    bm_fake_put(RTC_ISR, BM_RTC_ISR_INITF);
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_RTC_LOCK_CHECK, NULL, 0U, &rl));
    TEST_ASSERT_EQUAL_UINT8(1U, s_r[0]);
}

static void test_bench_sup_breadcrumb_from_refused_refresh(void)
{
    bm_sup_reset();
    const int id = bm_sup_register("main");
    TEST_ASSERT_EQUAL(0, id);
    TEST_ASSERT_FALSE(bm_sup_poll()); /* main has not checked in */
    TEST_ASSERT_EQUAL_HEX32(0x00010000UL, bm_fake_get(RTC_BKP(BM_BKP_REG_SUP_CRUMB)));
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_SUP_BREADCRUMB, NULL, 0U, &rl));
    TEST_ASSERT_EQUAL_UINT32(8U, rl);
    TEST_ASSERT_EQUAL_HEX32(1U, bm_get_le32(s_r));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_get_le32(&s_r[4]));
    /* A healthy refresh leaves the breadcrumb alone. */
    bm_sup_checkin(id);
    TEST_ASSERT_TRUE(bm_sup_poll());
    TEST_ASSERT_EQUAL_HEX32(0x00010000UL, bm_fake_get(RTC_BKP(BM_BKP_REG_SUP_CRUMB)));
    bm_sup_reset();
}

static void test_bench_boot_trace_arms_tp0(void)
{
    const uint8_t on = 1U;
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_BOOT_TRACE, &on, 1U, &rl));
    TEST_ASSERT_EQUAL_HEX32(0xBE000001UL, bm_fake_get(RTC_BKP(BM_BKP_REG_BENCH)));
    bm_fake_log_clear();
    bm_bench_boot_trace();
    TEST_ASSERT_TRUE(bm_fake_log_find(0U, GPIOE_BSRR, 0U, 0U) >= 0);
    TEST_ASSERT_TRUE(bm_fake_log_find(0U, GPIOE_BSRR, 0xFFFFFFFFUL, 1UL << 7) >= 0);
    TEST_ASSERT_EQUAL_UINT32(1U, (bm_fake_get(GPIOE_MODER) >> 14) & 3U);
    const uint8_t off = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_BOOT_TRACE, &off, 1U, &rl));
    bm_fake_log_clear();
    bm_bench_boot_trace();
    TEST_ASSERT_EQUAL(-1, bm_fake_log_find(0U, GPIOE_BSRR, 0U, 0U));
    /* A value without the marker is not taken as flags. */
    bm_fake_put(RTC_BKP(BM_BKP_REG_BENCH), 0x00000001UL);
    bm_bench_boot_trace();
    TEST_ASSERT_EQUAL(-1, bm_fake_log_find(0U, GPIOE_BSRR, 0U, 0U));
}

static void test_bench_mco1_selects_hse_div5(void)
{
    const uint8_t on = 1U;
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_MCO1, &on, 1U, &rl));
    const uint32_t cfgr = bm_fake_get(RCC_CFGR);
    TEST_ASSERT_EQUAL_UINT32(2U, (cfgr & BM_RCC_CFGR_MCO1_Msk) >> BM_RCC_CFGR_MCO1_Pos);
    TEST_ASSERT_EQUAL_UINT32(7U, (cfgr & BM_RCC_CFGR_MCO1PRE_Msk) >> BM_RCC_CFGR_MCO1PRE_Pos);
}

static void test_bench_bkpsram_pattern_write_and_check(void)
{
    const uint8_t w = 1U;
    const uint8_t chk = 2U;
    size_t rl = 99U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_BKPSRAM_PATTERN, &w, 1U, &rl));
    TEST_ASSERT_EQUAL_UINT32(0U, rl);
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_BKPSRAM_PATTERN, &chk, 1U, &rl));
    TEST_ASSERT_EQUAL_UINT32(8U, rl);
    TEST_ASSERT_EQUAL_UINT32(BM_BKPSRAM_TEST_LEN / 4U, bm_get_le32(s_r));
    TEST_ASSERT_EQUAL_UINT32(BM_BKPSRAM_TEST_LEN / 4U, bm_get_le32(&s_r[4]));
    bm_fake_put(BKPSRAM_TEST + 8U, 0U); /* one word lost */
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_BKPSRAM_PATTERN, &chk, 1U, &rl));
    TEST_ASSERT_EQUAL_UINT32((BM_BKPSRAM_TEST_LEN / 4U) - 1U, bm_get_le32(s_r));
}

static void test_bench_flash_inject_reports_sr(void)
{
    for (uint8_t kind = 1U; kind <= 3U; kind++) {
        size_t rl = 0U;
        TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_FLASH_INJECT, &kind, 1U, &rl));
        TEST_ASSERT_EQUAL_UINT32(5U, rl);
        TEST_ASSERT_EQUAL_HEX32(bm_fake_get(FLASH_SR), bm_get_le32(&s_r[1]));
    }
}

static void test_bench_time_pulse_follows_the_tick(void)
{
    bm_bench_init(); /* registers the 1 ms hook */
    bm_fake_set_read_hook(NULL);
    g_bm_time_ms = 1001U;
    uint8_t a[8];
    le32(a, 2U);     /* every 2 ms */
    le32(&a[4], 3U); /* three pulses */
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_TIME_PULSE, a, 8U, &rl));
    uint32_t rises = 0U;
    uint32_t at[3] = {0U, 0U, 0U};
    for (uint32_t t = 0U; t < 12U; t++) {
        bm_fake_log_clear();
        bm_time_tick_isr();
        /* A BSRR write of bit 8 alone sets TP1 (PE8). */
        if (bm_fake_log_find(0U, GPIOE_BSRR, 0xFFFFFFFFUL, 1UL << 8) >= 0) {
            if (rises < 3U) {
                at[rises] = g_bm_time_ms;
            }
            rises++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(3U, rises);
    TEST_ASSERT_EQUAL_UINT32(1002U, at[0]);
    TEST_ASSERT_EQUAL_UINT32(1004U, at[1]);
    TEST_ASSERT_EQUAL_UINT32(1006U, at[2]);
}

static void test_bench_log_swo_frames_records_with_cobs(void)
{
    bm_log_init(NULL, NULL, 0U);
    (void)bm_fake_periph(0xE0000000UL, (uint32_t)sizeof(bm_itm_regs_t)); /* the whole ITM block */
    bm_fake_put(ITM_TCR, BM_ITM_TCR_ITMENA);
    bm_fake_put(ITM_TER, 1UL << 1);
    bm_fake_put(ITM_PORT1, 1U); /* FIFO ready */
    const uint8_t on = 1U;
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_LOG_SWO, &on, 1U, &rl));
    bm_fake_set_read_hook(NULL);
    bm_fake_log_clear();
    BM_LOG(BM_LOG_INFO, "swo %d", (int32_t)5);
    const size_t n = bm_fake_log_count();
    TEST_ASSERT_TRUE(n > 2U);
    /* Every byte goes to port 1; the record ends with the 0x00 delimiter
     * and has no other zero byte. */
    for (size_t i = 0U; i < n; i++) {
        TEST_ASSERT_EQUAL_HEX32(ITM_PORT1, bm_fake_log(i)->addr);
        TEST_ASSERT_TRUE((i == (n - 1U)) == (bm_fake_log(i)->value == 0U));
    }
    const uint8_t off = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_LOG_SWO, &off, 1U, &rl));
}

static void test_bench_fpu_latency_reports_fpccr(void)
{
    bm_fake_put(FPU_FPCCR, 0xC0000000UL);
    g_fake_control = BM_CONTROL_FPCA;
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, run(BM_TR_FPU_LATENCY, NULL, 0U, &rl)); /* no interrupts here */
    TEST_ASSERT_EQUAL_UINT32(32U, rl);
    TEST_ASSERT_EQUAL_HEX32(0xC0000000UL, bm_get_le32(&s_r[28]));
    /* Case 0 cleared FPCA; the FPU instruction of cases 1 and 2 would set it
     * again on the target. */
    TEST_ASSERT_EQUAL_HEX32(0U, g_fake_control & BM_CONTROL_FPCA);
}

static void test_bench_iwdg_timeout_trace_blocks_checkin(void)
{
    s_blocked = false;
    const uint8_t a[5] = {20, 0, 0, 0, 0};
    size_t rl = 99U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_IWDG_TIMEOUT_TRACE, a, 5U, &rl));
    TEST_ASSERT_EQUAL_UINT32(0U, rl);
    TEST_ASSERT_TRUE(s_blocked);
    /* Five refreshes, each marked by a TP2 (PE9) rising edge. */
    size_t refresh = 0U;
    size_t marks = 0U;
    for (size_t i = 0U; i < bm_fake_log_count(); i++) {
        const bm_fake_write_t *w = bm_fake_log(i);
        if ((w->addr == BM_IWDG_BASE) && (w->value == BM_IWDG_KEY_REFRESH)) {
            refresh++;
        }
        if ((w->addr == GPIOE_BSRR) && (w->value == (1UL << 9))) {
            marks++;
        }
    }
    TEST_ASSERT_TRUE(refresh >= 5U);
    TEST_ASSERT_EQUAL_UINT32(5U, marks);
}

static void test_bench_exti_loop_restores_line_4(void)
{
    s_restores = 0U;
    uint8_t a[8];
    le32(a, 1000U);
    le32(&a[4], 3U);
    size_t rl = 0U;
    TEST_ASSERT_EQUAL(BM_OK, run(BM_TR_EXTI_LOOP_COUNT, a, 8U, &rl));
    TEST_ASSERT_EQUAL_UINT32(12U, rl);
    TEST_ASSERT_EQUAL_UINT32(1U, s_restores);
    TEST_ASSERT_EQUAL_UINT32(0U, bm_get_le32(s_r)); /* no edges on the host */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_bench_ids_29_to_66_all_served);
    RUN_TEST(test_bench_not_served_is_unsupported);
    RUN_TEST(test_bench_wrong_argument_length_is_badarg);
    RUN_TEST(test_bench_valid_calls_reach_handler_with_reply_length);
    RUN_TEST(test_bench_argument_values_checked);
    RUN_TEST(test_bench_can_esr_reads_register);
    RUN_TEST(test_bench_pwr_audit_reads_registers);
    RUN_TEST(test_bench_gpio_lock_probe_restores_unlocked_pin);
    RUN_TEST(test_bench_rtc_lock_check_reports_registers);
    RUN_TEST(test_bench_sup_breadcrumb_from_refused_refresh);
    RUN_TEST(test_bench_boot_trace_arms_tp0);
    RUN_TEST(test_bench_mco1_selects_hse_div5);
    RUN_TEST(test_bench_bkpsram_pattern_write_and_check);
    RUN_TEST(test_bench_flash_inject_reports_sr);
    RUN_TEST(test_bench_time_pulse_follows_the_tick);
    RUN_TEST(test_bench_log_swo_frames_records_with_cobs);
    RUN_TEST(test_bench_fpu_latency_reports_fpccr);
    RUN_TEST(test_bench_iwdg_timeout_trace_blocks_checkin);
    RUN_TEST(test_bench_exti_loop_restores_line_4);
    return UNITY_END();
}
