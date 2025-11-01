/* SPDX-License-Identifier: Apache-2.0 */
/* UT-IRQ-02 to UT-IRQ-05: priority encoding, AIRCR, RTOS boundary, EXTI
 * port ownership, BASEPRI nesting, the NVIC register writes and the EXTI
 * configuration, vectors and dispatch. */
#include "unity.h"

#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_exti.h"
#include "bm_nvic.h"
#include "test_support.h"

void setUp(void)
{
    bm_test_reset();
}

void tearDown(void)
{
}

/* UT-IRQ-02: level n is written as n << 4; AIRCR carries VECTKEY. */
static void test_UT_IRQ_02_encoding(void)
{
    TEST_ASSERT_EQUAL_HEX8(0x50, bm_nvic_level_to_byte(5));
    TEST_ASSERT_EQUAL_HEX8(0xF0, bm_nvic_level_to_byte(15));
    TEST_ASSERT_EQUAL_HEX8(0x00, bm_nvic_level_to_byte(0));
    const uint32_t a = bm_nvic_aircr_value(0xFA050000UL);
    TEST_ASSERT_EQUAL_HEX32(0x05FA0000UL, a & 0xFFFF0000UL);
    TEST_ASSERT_EQUAL_HEX32(0x300UL, a & 0x700UL);
    TEST_ASSERT_EQUAL_HEX32(0, a & BM_SCB_AIRCR_SYSRESETREQ);
}

static void test_UT_IRQ_02_enable_writes_ipr(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_nvic_enable(BM_IRQ_USART2, 7));
    /* IRQ 38: IPR word 9, byte 2. */
    TEST_ASSERT_EQUAL_HEX32(0x00700000UL, bm_fake_get(0xE000E100UL + 0x300U + 36U));
    TEST_ASSERT_EQUAL_HEX32(1UL << 6, bm_fake_get(0xE000E104UL));
    TEST_ASSERT_EQUAL(7, bm_nvic_get_level(BM_IRQ_USART2));
    TEST_ASSERT_EQUAL(BM_OK, bm_nvic_enable(BM_IRQ_SYSTICK, 15));
    TEST_ASSERT_EQUAL_HEX32(0xF0000000UL, bm_fake_get(0xE000ED20UL) & 0xFF000000UL);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_nvic_enable(BM_IRQ_USART2, 16));
}

/* UT-IRQ-03: RTOS-aware sources are refused at levels 0 to 4. */
static void test_UT_IRQ_03_rtos_boundary(void)
{
    for (uint8_t l = 0; l < 5; l++) {
        TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_nvic_enable_rtos(BM_IRQ_I2C1_EV, l));
    }
    TEST_ASSERT_EQUAL(BM_OK, bm_nvic_enable_rtos(BM_IRQ_I2C1_EV, 5));
}

/* UT-IRQ-03: EXTI line 0 mapped to PE refuses PA (the PA0/PE0 conflict). */
static void test_UT_IRQ_03_exti_busy(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(0, BM_PORT_E, BM_EXTI_RISING, NULL, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_BUSY, bm_exti_config(0, BM_PORT_A, BM_EXTI_RISING, NULL, NULL));
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(0, BM_PORT_E, BM_EXTI_FALLING, NULL, NULL));
    /* PR cleared by writing 1 before IMR unmask. */
    const long pr = bm_fake_log_find(0, BM_EXTI_BASE + 0x14U, 1U, 1U);
    const long imr = bm_fake_log_find((size_t)(pr < 0 ? 0 : pr), BM_EXTI_BASE + 0x00U, 1U, 1U);
    TEST_ASSERT_TRUE(pr >= 0 && imr > pr);
    bm_exti_release(0);
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(0, BM_PORT_A, BM_EXTI_RISING, NULL, NULL));
    bm_exti_release(0);
}

/* UT-IRQ-03: BASEPRI nesting restores; an existing stricter mask is kept. */
static void test_UT_IRQ_03_basepri_nesting(void)
{
    const uint32_t a = bm_crit_enter();
    TEST_ASSERT_EQUAL_HEX32(0x50, g_fake_basepri);
    const uint32_t b = bm_crit_enter();
    TEST_ASSERT_EQUAL_HEX32(0x50, g_fake_basepri);
    bm_crit_exit(b);
    TEST_ASSERT_EQUAL_HEX32(0x50, g_fake_basepri);
    bm_crit_exit(a);
    TEST_ASSERT_EQUAL_HEX32(0, g_fake_basepri);
    g_fake_basepri = 0x20; /* stricter */
    const uint32_t c = bm_crit_enter();
    TEST_ASSERT_EQUAL_HEX32(0x20, g_fake_basepri);
    bm_crit_exit(c);
    TEST_ASSERT_EQUAL_HEX32(0x20, g_fake_basepri);
    const uint32_t d = bm_crit_enter_all();
    TEST_ASSERT_EQUAL(1, g_fake_primask);
    bm_crit_exit_all(d);
    TEST_ASSERT_EQUAL(0, g_fake_primask);
}

static uint32_t s_cb_count;
static void cb(uint8_t line, void *ctx)
{
    (void)ctx;
    (void)line;
    s_cb_count++;
}

/* BM-IRQ-06: dispatch clears only the pending bit, then calls back. */
static void test_UT_IRQ_03_dispatch_clears_bit(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(7, BM_PORT_E, BM_EXTI_RISING, cb, NULL));
    bm_fake_put(BM_EXTI_BASE + 0x14U, (1UL << 7) | (1UL << 9));
    bm_fake_log_clear();
    s_cb_count = 0;
    bm_exti_dispatch(0x03E0UL);
    TEST_ASSERT_EQUAL(1, s_cb_count);
    TEST_ASSERT_EQUAL(1, bm_fake_log_writes_to(BM_EXTI_BASE + 0x14U));
    TEST_ASSERT_EQUAL_HEX32(1UL << 7, bm_fake_log(0)->value);
    bm_exti_release(7);
}

#define NVIC_ISER(n) (0xE000E100UL + 0x000U + 4U * (n))
#define NVIC_ICER(n) (0xE000E100UL + 0x080U + 4U * (n))
#define NVIC_ISPR(n) (0xE000E100UL + 0x100U + 4U * (n))
#define NVIC_ICPR(n) (0xE000E100UL + 0x180U + 4U * (n))
#define NVIC_IPR(n)  (0xE000E100UL + 0x300U + 4U * (n))
#define SCB_AIRCR    0xE000ED0CUL
#define SCB_SHPR(n)  (0xE000ED18UL + 4U * (n))
#define SCB_SHCSR    0xE000ED24UL

/* UT-IRQ-04 (BM-IRQ-01, BM-IRQ-02): bm_nvic_init writes AIRCR once with
 * VECTKEY, PRIGROUP 3 and no SYSRESETREQ, sets the configurable faults to
 * level 0 and PendSV and SysTick to 15 without touching the other SHPR
 * bytes, enables MemManage, BusFault and UsageFault in SHCSR, then
 * barriers (PM0214 SCB registers). */
static void test_UT_IRQ_04_nvic_init(void)
{
    bm_fake_put(SCB_AIRCR, 0xFA050000UL | (7UL << 8) | BM_SCB_AIRCR_SYSRESETREQ);
    bm_fake_put(SCB_SHPR(0), 0xA0B0C0D0UL);
    bm_fake_put(SCB_SHPR(2), 0x00001234UL); /* debug monitor and reserved bytes */
    bm_nvic_init();
    TEST_ASSERT_EQUAL(1, bm_fake_log_writes_to(SCB_AIRCR));
    TEST_ASSERT_EQUAL_HEX32(0x05FA0300UL, bm_fake_get(SCB_AIRCR));
    TEST_ASSERT_EQUAL_HEX32(0xA0000000UL, bm_fake_get(SCB_SHPR(0))); /* bytes 0 to 2 at level 0 */
    TEST_ASSERT_EQUAL_HEX32(0xF0F01234UL, bm_fake_get(SCB_SHPR(2)));
    TEST_ASSERT_EQUAL_HEX32(BM_SCB_SHCSR_MEMFAULTENA | BM_SCB_SHCSR_BUSFAULTENA | BM_SCB_SHCSR_USGFAULTENA,
                            bm_fake_get(SCB_SHCSR));
    TEST_ASSERT_TRUE(g_fake_dsb_count >= 1U);
    TEST_ASSERT_EQUAL(15, bm_nvic_get_level(BM_IRQ_SYSTICK));
    TEST_ASSERT_EQUAL(15, bm_nvic_get_level(BM_IRQ_PENDSV));
    TEST_ASSERT_EQUAL(0, bm_nvic_get_level(BM_IRQ_BUSFAULT));
}

/* UT-IRQ-04 (BM-IRQ-02): enable clears a stale pending bit (ICPR) before
 * setting ISER, both one-bit writes; a system handler gets only its SHPR
 * byte; out-of-range numbers and levels are refused with no write; disable,
 * set-pending and clear-pending write one bit to ICER, ISPR and ICPR and
 * ignore numbers outside 0 to 81; is_enabled reads ISER. */
static void test_UT_IRQ_04_nvic_lines(void)
{
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_nvic_enable((int)BM_IRQ_COUNT, 5));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_nvic_enable(-13, 5));
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());

    TEST_ASSERT_EQUAL(BM_OK, bm_nvic_enable(BM_IRQ_EXTI15_10, 9)); /* IRQ 40 */
    const long icpr = bm_fake_log_find(0, NVIC_ICPR(1), 0, 0);
    const long iser = bm_fake_log_find(0, NVIC_ISER(1), 0, 0);
    TEST_ASSERT_TRUE((icpr >= 0) && (iser > icpr));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(8), bm_fake_log((size_t)icpr)->value);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(8), bm_fake_log((size_t)iser)->value);
    TEST_ASSERT_EQUAL_HEX32(0x90UL, bm_fake_get(NVIC_IPR(10)) & 0xFFU); /* IRQ 40: IPR10 byte 0 */
    TEST_ASSERT_TRUE(bm_nvic_is_enabled(BM_IRQ_EXTI15_10));
    TEST_ASSERT_FALSE(bm_nvic_is_enabled(BM_IRQ_EXTI0));
    TEST_ASSERT_FALSE(bm_nvic_is_enabled(-1));
    TEST_ASSERT_FALSE(bm_nvic_is_enabled((int)BM_IRQ_COUNT));

    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_OK, bm_nvic_enable(BM_IRQ_SVCALL, 14)); /* SHPR2 byte 3 */
    TEST_ASSERT_EQUAL_HEX32(0xE0000000UL, bm_fake_get(SCB_SHPR(1)));
    TEST_ASSERT_EQUAL(14, bm_nvic_get_level(BM_IRQ_SVCALL));
    TEST_ASSERT_EQUAL(1, bm_fake_log_count()); /* no ISER or ICPR write */

    bm_fake_log_clear();
    const uint32_t dsb = g_fake_dsb_count;
    bm_nvic_disable(BM_IRQ_EXTI15_10);
    bm_nvic_set_pending(BM_IRQ_EXTI0);
    bm_nvic_clear_pending(BM_IRQ_USART2);
    TEST_ASSERT_EQUAL(3, bm_fake_log_count());
    TEST_ASSERT_EQUAL_HEX32(NVIC_ICER(1), bm_fake_log(0)->addr);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(8), bm_fake_log(0)->value);
    TEST_ASSERT_EQUAL_HEX32(NVIC_ISPR(0), bm_fake_log(1)->addr);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(6), bm_fake_log(1)->value);
    TEST_ASSERT_EQUAL_HEX32(NVIC_ICPR(1), bm_fake_log(2)->addr);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(6), bm_fake_log(2)->value); /* IRQ 38 */
    TEST_ASSERT_EQUAL_UINT32(dsb + 1U, g_fake_dsb_count);      /* disable completes before return */
    bm_fake_log_clear();
    bm_nvic_disable(-1);
    bm_nvic_disable((int)BM_IRQ_COUNT);
    bm_nvic_set_pending(-2);
    bm_nvic_set_pending((int)BM_IRQ_COUNT);
    bm_nvic_clear_pending(-2);
    bm_nvic_clear_pending((int)BM_IRQ_COUNT);
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());

    /* PRIMASK section entered with interrupts already off stays off. */
    g_fake_primask = 1U;
    const uint32_t prev = bm_crit_enter_all();
    bm_crit_exit_all(prev);
    TEST_ASSERT_EQUAL(1, g_fake_primask);
}

#define EXTI_IMR    (BM_EXTI_BASE + 0x00U)
#define EXTI_RTSR   (BM_EXTI_BASE + 0x08U)
#define EXTI_FTSR   (BM_EXTI_BASE + 0x0CU)
#define EXTI_SWIER  (BM_EXTI_BASE + 0x10U)
#define EXTI_PR     (BM_EXTI_BASE + 0x14U)
#define EXTICR(n)   (BM_SYSCFG_BASE + 0x08U + 4U * (n))
#define RCC_APB2ENR (BM_RCC_BASE + 0x44U)

/* UT-IRQ-05 (BM-IRQ-04): bm_exti_config checks its arguments, enables the
 * SYSCFG clock, masks the line, routes the port in EXTICRx (4 bits per
 * line), programs RTSR and FTSR for the edge (clearing the other), clears
 * PR by writing 1 and only then unmasks IMR (RM0090 EXTI and SYSCFG). */
static void test_UT_IRQ_05_exti_config(void)
{
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_exti_config(16, BM_PORT_A, BM_EXTI_RISING, NULL, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_exti_config(3, BM_PORT_COUNT, BM_EXTI_RISING, NULL, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_exti_config(3, BM_PORT_C, (bm_exti_edge_t)0, NULL, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_exti_config(3, BM_PORT_C, (bm_exti_edge_t)4, NULL, NULL));
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());

    bm_fake_put(EXTI_IMR, BM_BIT(3) | BM_BIT(4)); /* line 3 left unmasked by an earlier user */
    bm_fake_put(EXTICR(0), 0x4321UL);             /* lines 0 to 3 on E, C, B, D */
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(3, BM_PORT_C, BM_EXTI_BOTH, NULL, NULL));
    TEST_ASSERT_TRUE(bm_fake_get(RCC_APB2ENR) & BM_RCC_APB2ENR_SYSCFGEN);
    TEST_ASSERT_EQUAL_HEX32(0x2321UL, bm_fake_get(EXTICR(0)));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(3), bm_fake_get(EXTI_RTSR));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(3), bm_fake_get(EXTI_FTSR));
    const long mask = bm_fake_log_find(0, EXTI_IMR, BM_BIT(3), 0U);
    const long route = bm_fake_log_find(0, EXTICR(0), 0, 0);
    const long pr = bm_fake_log_find(0, EXTI_PR, 0, 0);
    const long unmask = bm_fake_log_find(0, EXTI_IMR, BM_BIT(3), BM_BIT(3));
    TEST_ASSERT_TRUE((mask >= 0) && (route > mask) && (pr > route) && (unmask > pr));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(3), bm_fake_log((size_t)pr)->value); /* write 1 to that bit only */
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(3) | BM_BIT(4), bm_fake_get(EXTI_IMR));

    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(3, BM_PORT_C, BM_EXTI_FALLING, NULL, NULL));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(EXTI_RTSR));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(3), bm_fake_get(EXTI_FTSR));
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(3, BM_PORT_C, BM_EXTI_RISING, NULL, NULL));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(3), bm_fake_get(EXTI_RTSR));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(EXTI_FTSR));
    bm_exti_release(3);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(4), bm_fake_get(EXTI_IMR));
}

/* UT-IRQ-05 (BM-IRQ-04): the internal lines (PVD 16, RTC alarm 17, RTC
 * wake-up 22) take an edge and are cleared and unmasked with no EXTICR
 * write; any other line is refused. Each line maps to its NVIC vector
 * (EXTI0 to EXTI4, EXTI9_5, EXTI15_10, PVD, RTC_Alarm, RTC_WKUP). Mask
 * touches only lines 0 to 22, and release only frees lines 0 to 15. */
static void test_UT_IRQ_05_exti_internal_and_vectors(void)
{
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_exti_config_internal(5, BM_EXTI_RISING));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_exti_config_internal(18, BM_EXTI_RISING));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_exti_config_internal(BM_EXTI_LINE_PVD, (bm_exti_edge_t)0));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_exti_config_internal(BM_EXTI_LINE_PVD, (bm_exti_edge_t)4));
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config_internal(BM_EXTI_LINE_RTC_WKUP, BM_EXTI_RISING));
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config_internal(BM_EXTI_LINE_RTC_ALARM, BM_EXTI_RISING));
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config_internal(BM_EXTI_LINE_PVD, BM_EXTI_BOTH));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(16) | BM_BIT(17) | BM_BIT(22), bm_fake_get(EXTI_IMR));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(16) | BM_BIT(17) | BM_BIT(22), bm_fake_get(EXTI_RTSR));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(16), bm_fake_get(EXTI_FTSR));
    TEST_ASSERT_EQUAL(3, bm_fake_log_writes_to(EXTI_PR));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(EXTICR(0)) + bm_fake_log_writes_to(EXTICR(1)));

    const struct {
        uint8_t line;
        int irq;
    } map[] = {{0, BM_IRQ_EXTI0},   {4, BM_IRQ_EXTI4},      {5, BM_IRQ_EXTI9_5},
               {9, BM_IRQ_EXTI9_5}, {10, BM_IRQ_EXTI15_10}, {15, BM_IRQ_EXTI15_10},
               {16, BM_IRQ_PVD},    {17, BM_IRQ_RTC_Alarm}, {22, BM_IRQ_RTC_WKUP}};
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        bm_fake_put(NVIC_ISER(map[i].irq / 32), 0U);
        TEST_ASSERT_EQUAL(BM_OK, bm_exti_irq_enable(map[i].line, 12));
        TEST_ASSERT_TRUE_MESSAGE(bm_nvic_is_enabled(map[i].irq), "wrong vector");
        TEST_ASSERT_EQUAL(12, bm_nvic_get_level(map[i].irq));
    }
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_exti_irq_enable(18, 12));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_exti_irq_enable(23, 12));

    bm_exti_mask(BM_EXTI_LINE_RTC_WKUP);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(16) | BM_BIT(17), bm_fake_get(EXTI_IMR));
    bm_fake_log_clear();
    bm_exti_mask(23);
    bm_exti_release(16);
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(16) | BM_BIT(17), bm_fake_get(EXTI_IMR));
}

void EXTI0_IRQHandler(void);
void EXTI1_IRQHandler(void);
void EXTI2_IRQHandler(void);
void EXTI3_IRQHandler(void);
void EXTI4_IRQHandler(void);
void EXTI9_5_IRQHandler(void);
void EXTI15_10_IRQHandler(void);

/* EXTI_PR is rc_w1: writing 1 clears that bit and leaves the others. The
 * mirror holds the value before the write, which the fake has already
 * overwritten when the hook runs. */
static uint32_t s_pr;

static void pr_set(uint32_t v)
{
    s_pr = v;
    bm_fake_put(EXTI_PR, v);
}

static void exti_pr_hook(uint32_t addr, uint32_t value)
{
    bm_test_basic_write_hook(addr, value);
    if (addr == EXTI_PR) {
        pr_set(s_pr & ~value);
    }
}

static uint8_t s_last_line;
static void *s_last_ctx;
static void cb_line(uint8_t line, void *ctx)
{
    s_last_line = line;
    s_last_ctx = ctx;
    s_cb_count++;
}

/* UT-IRQ-05 (BM-IRQ-06): each EXTI vector dispatches only its own lines,
 * only when both pending and unmasked, clears each pending bit with a
 * single-bit PR write before the callback (none for a line without one),
 * counts the event and reads PR back; clear, pending and the software
 * trigger use PR and SWIER one bit at a time. */
static void test_UT_IRQ_05_exti_vectors_dispatch(void)
{
    static int ctx;
    pr_set(0U);
    bm_fake_set_write_hook(exti_pr_hook);
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(0, BM_PORT_A, BM_EXTI_RISING, cb_line, &ctx));
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(2, BM_PORT_B, BM_EXTI_RISING, cb_line, &ctx));
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(4, BM_PORT_D, BM_EXTI_RISING, NULL, NULL));
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(6, BM_PORT_E, BM_EXTI_RISING, cb_line, &ctx));
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(11, BM_PORT_E, BM_EXTI_FALLING, cb_line, &ctx));
    const uint32_t before[5] = {bm_exti_event_count(0), bm_exti_event_count(2), bm_exti_event_count(4),
                                bm_exti_event_count(6), bm_exti_event_count(11)};

    /* All five lines pending, plus line 1 which is masked. */
    pr_set(BM_BIT(0) | BM_BIT(1) | BM_BIT(2) | BM_BIT(4) | BM_BIT(6) | BM_BIT(11));
    bm_fake_log_clear();
    s_cb_count = 0;
    EXTI1_IRQHandler(); /* line 1 masked: nothing */
    EXTI3_IRQHandler(); /* not pending: nothing */
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(EXTI_PR));
    EXTI2_IRQHandler();
    TEST_ASSERT_EQUAL(1, s_cb_count);
    TEST_ASSERT_EQUAL_UINT8(2, s_last_line);
    TEST_ASSERT_EQUAL_PTR(&ctx, s_last_ctx);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(2), bm_fake_log((size_t)bm_fake_log_find(0, EXTI_PR, 0, 0))->value);
    EXTI0_IRQHandler();
    EXTI4_IRQHandler(); /* no callback registered: counted only */
    EXTI9_5_IRQHandler();
    EXTI15_10_IRQHandler();
    TEST_ASSERT_EQUAL(4, s_cb_count);
    TEST_ASSERT_EQUAL_UINT8(11, s_last_line);
    TEST_ASSERT_EQUAL(5, bm_fake_log_writes_to(EXTI_PR));
    TEST_ASSERT_TRUE(bm_fake_reads_of(EXTI_PR) >= 7U); /* every vector reads PR back */
    TEST_ASSERT_EQUAL_UINT32(before[0] + 1U, bm_exti_event_count(0));
    TEST_ASSERT_EQUAL_UINT32(before[1] + 1U, bm_exti_event_count(2));
    TEST_ASSERT_EQUAL_UINT32(before[2] + 1U, bm_exti_event_count(4));
    TEST_ASSERT_EQUAL_UINT32(before[3] + 1U, bm_exti_event_count(6));
    TEST_ASSERT_EQUAL_UINT32(before[4] + 1U, bm_exti_event_count(11));
    TEST_ASSERT_EQUAL_UINT32(0U, bm_exti_event_count(BM_EXTI_LINE_PVD)); /* not counted here */

    pr_set(BM_BIT(17));
    TEST_ASSERT_TRUE(bm_exti_pending(BM_EXTI_LINE_RTC_ALARM));
    TEST_ASSERT_FALSE(bm_exti_pending(BM_EXTI_LINE_RTC_WKUP));
    bm_fake_log_clear();
    const size_t reads = bm_fake_reads_of(EXTI_PR);
    bm_exti_clear(BM_EXTI_LINE_RTC_ALARM);
    bm_exti_software_trigger(9);
    TEST_ASSERT_EQUAL(2, bm_fake_log_count());
    TEST_ASSERT_EQUAL_HEX32(EXTI_PR, bm_fake_log(0)->addr);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(17), bm_fake_log(0)->value);
    TEST_ASSERT_EQUAL(reads + 1U, bm_fake_reads_of(EXTI_PR)); /* clear reads back */
    TEST_ASSERT_EQUAL_HEX32(EXTI_SWIER, bm_fake_log(1)->addr);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(9), bm_fake_log(1)->value);

    bm_exti_release(0);
    bm_exti_release(2);
    bm_exti_release(4);
    bm_exti_release(6);
    bm_exti_release(11);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_IRQ_02_encoding);
    RUN_TEST(test_UT_IRQ_02_enable_writes_ipr);
    RUN_TEST(test_UT_IRQ_03_rtos_boundary);
    RUN_TEST(test_UT_IRQ_03_exti_busy);
    RUN_TEST(test_UT_IRQ_03_basepri_nesting);
    RUN_TEST(test_UT_IRQ_03_dispatch_clears_bit);
    RUN_TEST(test_UT_IRQ_04_nvic_init);
    RUN_TEST(test_UT_IRQ_04_nvic_lines);
    RUN_TEST(test_UT_IRQ_05_exti_config);
    RUN_TEST(test_UT_IRQ_05_exti_internal_and_vectors);
    RUN_TEST(test_UT_IRQ_05_exti_vectors_dispatch);
    return UNITY_END();
}
