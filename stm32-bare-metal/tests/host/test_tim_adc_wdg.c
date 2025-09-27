/* SPDX-License-Identifier: Apache-2.0 */
/* UT-TIM-01 to UT-TIM-04, UT-ADC-01 to UT-ADC-05, UT-WDG-01, UT-WDG-02,
 * UT-WDG-04 to UT-WDG-06: timer PSC/ARR search, input-capture processing,
 * ADC calibration maths, watchdog timing and the supervision helper, and
 * the register sequences of the PWM, input capture, LSI measurement, ADC
 * scan and watchdog drivers against the register fake. */
#include <stdbool.h>

#include "unity.h"

#include "bm_adc.h"
#include "bm_clock.h"
#include "bm_regs.h"
#include "bm_sup.h"
#include "bm_tim.h"
#include "bm_wdg.h"
#include "test_support.h"

#define IWDG_KR (BM_IWDG_BASE + 0x00U)

void setUp(void)
{
    bm_test_reset();
    bm_sup_reset();
}

void tearDown(void)
{
}

/* UT-TIM-01: every frequency from 1 Hz to 100 kHz on a dense sweep is met
 * within 0.1 percent from the 84 MHz timer clock with a 16-bit ARR. */
static void test_UT_TIM_01_psc_arr_sweep(void)
{
    const uint32_t clk = 84000000UL;
    uint32_t checked = 0U;
    for (uint32_t f = 1U; f <= 100000U; f = (f < 100U) ? (f + 1U) : (f + (f / 37U))) {
        uint16_t psc = 0U;
        uint32_t arr = 0U;
        TEST_ASSERT_EQUAL_MESSAGE(BM_OK, bm_tim_calc(clk, f, &psc, &arr, 0xFFFFU), "calc failed");
        TEST_ASSERT_TRUE(arr <= 0xFFFFU);
        const double actual = (double)clk / (((double)psc + 1.0) * ((double)arr + 1.0));
        const double err = (actual - (double)f) / (double)f;
        TEST_ASSERT_TRUE_MESSAGE((err < 0.001) && (err > -0.001), "error above 0.1 percent");
        checked++;
    }
    TEST_ASSERT_TRUE(checked > 200U);
    /* The self-test case: 1 kHz exactly. */
    uint16_t psc = 0U;
    uint32_t arr = 0U;
    TEST_ASSERT_EQUAL(BM_OK, bm_tim_calc(clk, 1000U, &psc, &arr, 0xFFFFU));
    TEST_ASSERT_EQUAL_UINT32(84000000UL, (uint32_t)(psc + 1U) * (arr + 1U) * 1000UL);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_tim_calc(clk, 0U, &psc, &arr, 0xFFFFU));
}

/* UT-TIM-02: capture processing, counter overflow between edges and
 * overcapture. */
static void test_UT_TIM_02_input_capture(void)
{
    bool ovf = false;
    uint32_t period = 0U;
    uint32_t high = 0U;
    bool oc = false;
    TEST_ASSERT_EQUAL(BM_OK, bm_ic_process(BM_TIM_SR_CC1IF, 999U, 249U, &ovf, &period, &high, &oc));
    TEST_ASSERT_EQUAL_UINT32(1000U, period);
    TEST_ASSERT_EQUAL_UINT32(250U, high);
    TEST_ASSERT_FALSE(oc);
    /* Update without a capture: the next period is longer than 65.5 ms. */
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bm_ic_process(BM_TIM_SR_UIF, 0U, 0U, &ovf, &period, &high, &oc));
    TEST_ASSERT_TRUE(ovf);
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_ic_process(BM_TIM_SR_CC1IF, 10U, 5U, &ovf, &period, &high, &oc));
    TEST_ASSERT_FALSE(ovf);
    /* Update and capture in the same interrupt is also out of range. */
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_ic_process(BM_TIM_SR_CC1IF | BM_TIM_SR_UIF, 10U, 5U, &ovf, &period, &high, &oc));
    TEST_ASSERT_EQUAL(BM_OK, bm_ic_process(BM_TIM_SR_CC1IF | BM_TIM_SR_CC1OF, 99U, 49U, &ovf, &period, &high, &oc));
    TEST_ASSERT_TRUE(oc);
}

/* UT-ADC-01: VDDA = 3300 mV x VREFINT_CAL / Vrefint_raw. */
static void test_UT_ADC_01_vdda(void)
{
    TEST_ASSERT_EQUAL_UINT16(3300U, bm_adc_vdda_mv(1489U, 1489U));
    TEST_ASSERT_EQUAL_UINT16(3000U, bm_adc_vdda_mv(1650U, 1500U));
    /* 3300 x 1500 / 1700 = 2911.76 -> 2912 */
    TEST_ASSERT_EQUAL_UINT16(2912U, bm_adc_vdda_mv(1700U, 1500U));
    TEST_ASSERT_EQUAL_UINT16(0U, bm_adc_vdda_mv(0U, 1500U));
    TEST_ASSERT_EQUAL_UINT16(1650U, bm_adc_raw_to_mv(2048U, 3300U));
}

/* UT-ADC-02: two-point temperature with VDDA scaling (0.1 degC). */
static void test_UT_ADC_02_temperature(void)
{
    TEST_ASSERT_EQUAL_INT16(300, bm_adc_temp_c10(958U, 3300U, 958U, 1207U));
    TEST_ASSERT_EQUAL_INT16(1100, bm_adc_temp_c10(1207U, 3300U, 958U, 1207U));
    /* Hand calculation: 1100 counts at 3.0 V is 1000 counts at 3.3 V;
     * 30 + 80 x (1000 - 958) / 249 = 43.49 degC -> 435. */
    TEST_ASSERT_EQUAL_INT16(435, bm_adc_temp_c10(1100U, 3000U, 958U, 1207U));
    /* Below the first point: 30 + 80 x (900 - 958) / 249 = 11.37 -> 114. */
    TEST_ASSERT_EQUAL_INT16(114, bm_adc_temp_c10(900U, 3300U, 958U, 1207U));
    TEST_ASSERT_EQUAL_INT16(INT16_MIN, bm_adc_temp_c10(900U, 3300U, 1207U, 958U));
}

/* UT-WDG-01: IWDG prescaler and reload from the LSI frequency, the
 * resulting timeout across the LSI range, and the WWDG tick. */
static void test_UT_WDG_01_timing(void)
{
    bm_iwdg_cfg_t c;
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_calc(1000U, 32000U, &c));
    TEST_ASSERT_EQUAL_UINT8(1U, c.pr); /* /8 */
    TEST_ASSERT_EQUAL_UINT16(3999U, c.rlr);
    TEST_ASSERT_EQUAL_UINT32(1000000U, bm_iwdg_timeout_us(&c, 32000U));
    /* The same configuration on a slow and a fast LSI: 0.68x to 1.88x. */
    TEST_ASSERT_EQUAL_UINT32(1882352U, bm_iwdg_timeout_us(&c, 17000U));
    TEST_ASSERT_EQUAL_UINT32(680851U, bm_iwdg_timeout_us(&c, 47000U));
    /* Calibrated: computed from the measured LSI, the timeout is right. */
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_calc(1000U, 17000U, &c));
    TEST_ASSERT_UINT32_WITHIN(5000U, 1000000U, bm_iwdg_timeout_us(&c, 17000U));
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_calc(1000U, 47000U, &c));
    TEST_ASSERT_UINT32_WITHIN(5000U, 1000000U, bm_iwdg_timeout_us(&c, 47000U));
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_calc(500U, 32000U, &c));
    TEST_ASSERT_EQUAL_UINT32(500000U, bm_iwdg_timeout_us(&c, 32000U));
    /* 40 s cannot be reached even with /256 at 32 kHz (32.8 s max). */
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_iwdg_calc(40000U, 32000U, &c));
    /* WWDG: 4096 x 8 / 42 MHz = 780 us per tick; 64 ticks to 0x3F. */
    const uint32_t tick = bm_wwdg_tick_ns(42000000UL, 3U);
    TEST_ASSERT_UINT32_WITHIN(1000U, 780190U, tick);
    TEST_ASSERT_UINT32_WITHIN(100U, 49932U, (64U * tick) / 1000U);
}

/* UT-WDG-02: the IWDG is refreshed only when every checkpoint checked in. */
static void test_UT_WDG_02_supervision(void)
{
    const int a = bm_sup_register("main");
    const int b = bm_sup_register("sensor");
    TEST_ASSERT_EQUAL(0, a);
    TEST_ASSERT_EQUAL(1, b);
    TEST_ASSERT_FALSE(bm_sup_poll());
    bm_sup_checkin(a);
    TEST_ASSERT_FALSE(bm_sup_poll());
    TEST_ASSERT_EQUAL_HEX32(0x2U, bm_sup_missing());
    TEST_ASSERT_EQUAL(0, (int)bm_fake_log_writes_to(IWDG_KR));
    bm_sup_checkin(b);
    TEST_ASSERT_TRUE(bm_sup_poll());
    TEST_ASSERT_EQUAL(1, (int)bm_fake_log_writes_to(IWDG_KR));
    TEST_ASSERT_EQUAL_HEX32(0xAAAAU, bm_fake_log((size_t)bm_fake_log_find(0, IWDG_KR, 0, 0))->value);
    /* After a refresh every checkpoint must check in again. */
    TEST_ASSERT_FALSE(bm_sup_poll());
    TEST_ASSERT_EQUAL(1, (int)bm_fake_log_writes_to(IWDG_KR));
    TEST_ASSERT_EQUAL_STRING("sensor", bm_sup_name(b));
    for (int i = 2; i < BM_SUP_MAX; i++) {
        TEST_ASSERT_EQUAL(i, bm_sup_register("x"));
    }
    TEST_ASSERT_EQUAL(-1, bm_sup_register("too many"));
}

#define RCC_CSR     (BM_RCC_BASE + 0x74U)
#define RCC_APB1ENR (BM_RCC_BASE + 0x40U)
#define RCC_APB2ENR (BM_RCC_BASE + 0x44U)
#define TIMR(b, o)  ((b) + (o))
#define T_CR1       0x00U
#define T_CR2       0x04U
#define T_SMCR      0x08U
#define T_DIER      0x0CU
#define T_SR        0x10U
#define T_EGR       0x14U
#define T_CCMR1     0x18U
#define T_CCMR2     0x1CU
#define T_CCER      0x20U
#define T_PSC       0x28U
#define T_ARR       0x2CU
#define T_CCR(n)    (0x34U + 4U * ((n) - 1U))
#define T_OR        0x50U
#define NVIC_ISER0  0xE000E100UL
#define NVIC_IPR(n) (0xE000E400UL + 4U * (n))

/* UT-TIM-03 (BM-TIM-01, BM-TIM-02): bm_pwm_init refuses an empty or too
 * wide channel mask, clocks TIM4, stops it, sets PWM mode 1 with preload
 * (OCxM 110, OCxPE) on all four channels, enables CCxE only for the chosen
 * ones and sets ARPE. The first bm_pwm_set writes PSC, ARR and CCR, then
 * URS, UG and only then CEN, so the first period uses the new values; a
 * later call while running does not generate another update. The duty is
 * (ARR + 1) x permille / 1000 through the preloaded CCR. */
static void test_UT_TIM_03_pwm(void)
{
    TEST_ASSERT_EQUAL(BM_CLK_OK, bm_clock_init()); /* TIMCLK1 84 MHz */
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_pwm_init(0U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_pwm_init(0x10U));
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());

    TEST_ASSERT_EQUAL(BM_OK, bm_pwm_init(0x5U)); /* channels 1 and 3 */
    TEST_ASSERT_TRUE(bm_fake_get(RCC_APB1ENR) & BM_RCC_APB1ENR_TIM4EN);
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_log((size_t)bm_fake_log_find(0, TIMR(BM_TIM4_BASE, T_CR1), 0, 0))->value);
    TEST_ASSERT_EQUAL_HEX32(0x6868UL, bm_fake_get(TIMR(BM_TIM4_BASE, T_CCMR1)));
    TEST_ASSERT_EQUAL_HEX32(0x6868UL, bm_fake_get(TIMR(BM_TIM4_BASE, T_CCMR2)));
    TEST_ASSERT_EQUAL_HEX32(0x0101UL, bm_fake_get(TIMR(BM_TIM4_BASE, T_CCER)));
    TEST_ASSERT_EQUAL_HEX32(BM_TIM_CR1_ARPE, bm_fake_get(TIMR(BM_TIM4_BASE, T_CR1)));

    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_pwm_set(0U, 1000U, 250U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_pwm_set(5U, 1000U, 250U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_pwm_set(1U, 1000U, 1001U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_pwm_set(1U, 0U, 250U)); /* no PSC and ARR for 0 Hz */
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_OK, bm_pwm_set(1U, 1000U, 250U));
    uint16_t psc = 0U;
    uint32_t arr = 0U;
    TEST_ASSERT_EQUAL(BM_OK, bm_tim_calc(84000000UL, 1000U, &psc, &arr, 0xFFFFU));
    TEST_ASSERT_EQUAL_UINT32(psc, bm_fake_get(TIMR(BM_TIM4_BASE, T_PSC)));
    TEST_ASSERT_EQUAL_UINT32(arr, bm_fake_get(TIMR(BM_TIM4_BASE, T_ARR)));
    TEST_ASSERT_EQUAL_UINT32(((arr + 1U) * 250U) / 1000U, bm_fake_get(TIMR(BM_TIM4_BASE, T_CCR(1))));
    const long ccr = bm_fake_log_find(0, TIMR(BM_TIM4_BASE, T_CCR(1)), 0, 0);
    const long urs = bm_fake_log_find(0, TIMR(BM_TIM4_BASE, T_CR1), BM_TIM_CR1_URS, BM_TIM_CR1_URS);
    const long ug = bm_fake_log_find(0, TIMR(BM_TIM4_BASE, T_EGR), BM_TIM_EGR_UG, BM_TIM_EGR_UG);
    const long cen = bm_fake_log_find(0, TIMR(BM_TIM4_BASE, T_CR1), BM_TIM_CR1_CEN, BM_TIM_CR1_CEN);
    TEST_ASSERT_TRUE((ccr >= 0) && (urs > ccr) && (ug > urs) && (cen > ug));
    TEST_ASSERT_EQUAL_HEX32(BM_TIM_CR1_ARPE | BM_TIM_CR1_URS | BM_TIM_CR1_CEN, bm_fake_get(TIMR(BM_TIM4_BASE, T_CR1)));

    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_OK, bm_pwm_set(3U, 1000U, 1000U)); /* running: no second UG */
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(TIMR(BM_TIM4_BASE, T_EGR)));
    TEST_ASSERT_EQUAL_UINT32(arr + 1U, bm_fake_get(TIMR(BM_TIM4_BASE, T_CCR(3)))); /* always high */

    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_pwm_duty(0U, 500U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_pwm_duty(5U, 500U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_pwm_duty(1U, 1001U));
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_OK, bm_pwm_duty(1U, 0U));
    TEST_ASSERT_EQUAL(BM_OK, bm_pwm_duty(4U, 500U));
    TEST_ASSERT_EQUAL(2, bm_fake_log_count()); /* one CCR write each, nothing else */
    TEST_ASSERT_EQUAL_UINT32(0U, bm_fake_get(TIMR(BM_TIM4_BASE, T_CCR(1))));
    TEST_ASSERT_EQUAL_UINT32(((arr + 1U) * 500U) / 1000U, bm_fake_get(TIMR(BM_TIM4_BASE, T_CCR(4))));

    /* The calculator's own limits: a clock below the frequency, missing
     * outputs and an empty ARR range. */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_tim_calc(999U, 1000U, &psc, &arr, 0xFFFFU));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_tim_calc(84000000UL, 1000U, NULL, &arr, 0xFFFFU));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_tim_calc(84000000UL, 1000U, &psc, NULL, 0xFFFFU));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_tim_calc(84000000UL, 1000U, &psc, &arr, 0U));
}

void TIM3_IRQHandler(void);

static uint32_t s_ic_period;
static uint32_t s_ic_high;
static void *s_ic_ctx;
static uint32_t s_ic_calls;

static void ic_cb(uint32_t period_us, uint32_t high_us, void *ctx)
{
    s_ic_period = period_us;
    s_ic_high = high_us;
    s_ic_ctx = ctx;
    s_ic_calls++;
}

static uint32_t ic_sr_write(void)
{
    const long w = bm_fake_log_find(0, TIMR(BM_TIM3_BASE, T_SR), 0, 0);
    TEST_ASSERT_TRUE(w >= 0);
    return bm_fake_log((size_t)w)->value;
}

/* UT-TIM-03 (BM-TIM-03, BM-TIM-04): bm_ic_init sets TIM3 to a 1 MHz count
 * (PSC 83 from 84 MHz), full 16-bit ARR, IC1 and IC2 both on TI1 (CC1S 01,
 * CC2S 10), CC1 rising and CC2 falling, slave reset mode on TI1FP1 (TS 101,
 * SMS 100), URS, UG, cleared flags, CC1IE and UIE, then CEN, and enables
 * TIM3 in the NVIC at level 1. The ISR clears UIF, CC1OF, CC2OF and CC2IF
 * by writing 0 to them only (rc_w0) and leaves CC1IF to the CCR1 read;
 * it reports a period, counts a range error after an overflow, counts an
 * overcapture, and works without a callback. */
static void test_UT_TIM_03_input_capture(void)
{
    TEST_ASSERT_EQUAL(BM_CLK_OK, bm_clock_init());
    static int ctx;
    bm_ic_stats_t st0;
    bm_ic_get_stats(&st0);
    TEST_ASSERT_EQUAL(BM_OK, bm_ic_init(ic_cb, &ctx));
    const uint32_t b = BM_TIM3_BASE;
    TEST_ASSERT_TRUE(bm_fake_get(RCC_APB1ENR) & BM_RCC_APB1ENR_TIM3EN);
    TEST_ASSERT_EQUAL_UINT32(83U, bm_fake_get(TIMR(b, T_PSC)));
    TEST_ASSERT_EQUAL_HEX32(0xFFFFU, bm_fake_get(TIMR(b, T_ARR)));
    TEST_ASSERT_EQUAL_HEX32(0x0201U, bm_fake_get(TIMR(b, T_CCMR1)));
    TEST_ASSERT_EQUAL_HEX32(0x0031U, bm_fake_get(TIMR(b, T_CCER)));
    TEST_ASSERT_EQUAL_HEX32(0x0054U, bm_fake_get(TIMR(b, T_SMCR)));
    TEST_ASSERT_EQUAL_HEX32(BM_TIM_DIER_CC1IE | BM_TIM_DIER_UIE, bm_fake_get(TIMR(b, T_DIER)));
    TEST_ASSERT_EQUAL_HEX32(BM_TIM_CR1_URS | BM_TIM_CR1_CEN, bm_fake_get(TIMR(b, T_CR1)));
    const long ug = bm_fake_log_find(0, TIMR(b, T_EGR), BM_TIM_EGR_UG, BM_TIM_EGR_UG);
    const long cen = bm_fake_log_find(0, TIMR(b, T_CR1), BM_TIM_CR1_CEN, BM_TIM_CR1_CEN);
    TEST_ASSERT_TRUE((ug >= 0) && (cen > ug));
    TEST_ASSERT_TRUE(bm_fake_get(NVIC_ISER0) & BM_BIT(29)); /* TIM3 is IRQ 29 */
    TEST_ASSERT_EQUAL_HEX32(0x10UL << 8, bm_fake_get(NVIC_IPR(7)) & 0xFF00UL);

    /* A 1 kHz, 25 percent signal. */
    bm_fake_put(TIMR(b, T_SR), BM_TIM_SR_CC1IF | BM_TIM_SR_CC2IF);
    bm_fake_put(TIMR(b, T_CCR(1)), 999U);
    bm_fake_put(TIMR(b, T_CCR(2)), 249U);
    bm_fake_log_clear();
    s_ic_calls = 0U;
    TIM3_IRQHandler();
    TEST_ASSERT_EQUAL_UINT32(1U, s_ic_calls);
    TEST_ASSERT_EQUAL_UINT32(1000U, s_ic_period);
    TEST_ASSERT_EQUAL_UINT32(250U, s_ic_high);
    TEST_ASSERT_EQUAL_PTR(&ctx, s_ic_ctx);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFUL & ~BM_TIM_SR_CC2IF, ic_sr_write()); /* CC1IF kept */

    /* An update without a capture, then a capture: out of range. */
    bm_fake_put(TIMR(b, T_SR), BM_TIM_SR_UIF);
    bm_fake_log_clear();
    bm_ic_isr();
    TEST_ASSERT_EQUAL_HEX32(0xFFFFUL & ~BM_TIM_SR_UIF, ic_sr_write());
    bm_fake_put(TIMR(b, T_SR), BM_TIM_SR_CC1IF);
    bm_ic_isr();
    TEST_ASSERT_EQUAL_UINT32(1U, s_ic_calls);
    /* Overcapture still reports the period and is counted. */
    bm_fake_put(TIMR(b, T_SR), BM_TIM_SR_CC1IF | BM_TIM_SR_CC1OF);
    bm_fake_put(TIMR(b, T_CCR(1)), 1999U);
    bm_fake_log_clear();
    bm_ic_isr();
    TEST_ASSERT_EQUAL_HEX32(0xFFFFUL & ~BM_TIM_SR_CC1OF, ic_sr_write());
    TEST_ASSERT_EQUAL_UINT32(2U, s_ic_calls);
    TEST_ASSERT_EQUAL_UINT32(2000U, s_ic_period);

    bm_ic_stats_t st;
    bm_ic_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(st0.captures + 2U, st.captures);
    TEST_ASSERT_EQUAL_UINT32(st0.range_errors + 1U, st.range_errors);
    TEST_ASSERT_EQUAL_UINT32(st0.overcaptures + 1U, st.overcaptures);
    TEST_ASSERT_EQUAL_UINT32(2000U, st.last_period_us);
    TEST_ASSERT_EQUAL_UINT32(250U, st.last_high_us);
    bm_ic_get_stats(NULL);

    /* No callback registered: the capture is still counted. */
    TEST_ASSERT_EQUAL(BM_OK, bm_ic_init(NULL, NULL));
    bm_fake_put(TIMR(b, T_SR), BM_TIM_SR_CC1IF);
    bm_ic_isr();
    bm_ic_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(st0.captures + 3U, st.captures);
    TEST_ASSERT_EQUAL_UINT32(2U, s_ic_calls);
}

#define TIM5_SR   TIMR(BM_TIM5_BASE, T_SR)
#define TIM5_CCR4 TIMR(BM_TIM5_BASE, T_CCR(4))

static bool s_lsi_up;          /* LSIRDY follows LSION */
static bool s_cc4_ready;       /* TIM5 CC4IF is set */
static uint32_t s_cc4_step;    /* TIM5 counts between two LSI edges */
static uint32_t s_cc4_capture; /* the last captured count */

static void lsi_read_hook(uint32_t addr, uint32_t *value)
{
    if ((addr == RCC_CSR) && s_lsi_up && ((*value & BM_RCC_CSR_LSION) != 0U)) {
        *value |= BM_RCC_CSR_LSIRDY;
    } else if ((addr == TIM5_SR) && s_cc4_ready) {
        *value |= BM_TIM_SR_CC4IF;
    } else if (addr == TIM5_CCR4) {
        s_cc4_capture += s_cc4_step;
        *value = s_cc4_capture;
    } else {
    }
}

/* UT-TIM-04 (BM-TIM-05): bm_lsi_measure starts the LSI and waits for
 * LSIRDY (bounded), routes LSI to TIM5 TI4 through TIM5_OR (TI4_RMP 01),
 * counts at the full 84 MHz (PSC 0, 32-bit ARR), captures IC4 on TI4
 * rising (CC4S 01, CC4E), averages 8 periods and stops TIM5 and restores
 * TIM5_OR afterwards. A missing output, a dead LSI, a capture that never
 * comes and a counter that does not move are each reported. */
static void test_UT_TIM_04_lsi_measure(void)
{
    TEST_ASSERT_EQUAL(BM_CLK_OK, bm_clock_init());
    bm_fake_set_read_hook(lsi_read_hook);
    s_lsi_up = true;
    s_cc4_ready = true;
    s_cc4_capture = 0U;
    s_cc4_step = 84000000UL / 32000UL; /* 2625 counts per LSI period */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_lsi_measure(NULL));
    uint32_t hz = 0U;
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_OK, bm_lsi_measure(&hz));
    TEST_ASSERT_EQUAL_UINT32(32000U, hz);
    TEST_ASSERT_TRUE(bm_fake_get(RCC_APB1ENR) & BM_RCC_APB1ENR_TIM5EN);
    const uint32_t b = BM_TIM5_BASE;
    TEST_ASSERT_EQUAL_HEX32(1UL << 6, bm_fake_log((size_t)bm_fake_log_find(0, TIMR(b, T_OR), 0, 0))->value);
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(TIMR(b, T_PSC)));
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFUL, bm_fake_get(TIMR(b, T_ARR)));
    TEST_ASSERT_EQUAL_HEX32(1UL << 8, bm_fake_get(TIMR(b, T_CCMR2)));
    TEST_ASSERT_EQUAL_HEX32(1UL << 12, bm_fake_get(TIMR(b, T_CCER)));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(TIMR(b, T_CR1))); /* stopped again */
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(TIMR(b, T_OR)));  /* TI4 back on the pin */
    TEST_ASSERT_EQUAL(9U, bm_fake_reads_of(TIM5_CCR4));       /* first edge plus 8 periods */

    /* A 17 kHz LSI (slowest in DS8626) is measured too. */
    s_cc4_step = 84000000UL / 17000UL;
    TEST_ASSERT_EQUAL(BM_OK, bm_lsi_measure(&hz));
    TEST_ASSERT_UINT32_WITHIN(17U, 17000U, hz);

    /* Counter does not move between edges: hardware error, no result. */
    s_cc4_step = 0U;
    hz = 7U;
    TEST_ASSERT_EQUAL(BM_ERR_HW, bm_lsi_measure(&hz));
    TEST_ASSERT_EQUAL_UINT32(7U, hz);

    /* No capture ever: bounded wait, TIM5 still stopped and restored. */
    s_cc4_ready = false;
    s_cc4_step = 2625U;
    bm_fake_put(TIMR(b, T_OR), 0x55U);
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_lsi_measure(&hz));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(TIMR(b, T_CR1)));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(TIMR(b, T_OR)));

    /* LSI never ready: TIM5 is not touched. */
    s_lsi_up = false;
    bm_fake_put(RCC_CSR, 0U);
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_lsi_measure(&hz));
    TEST_ASSERT_TRUE(bm_fake_get(RCC_CSR) & BM_RCC_CSR_LSION);
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(TIMR(b, T_CR1)));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(TIMR(b, T_OR)));
}

#define IWDG_PR      (BM_IWDG_BASE + 0x04U)
#define IWDG_RLR     (BM_IWDG_BASE + 0x08U)
#define IWDG_SR      (BM_IWDG_BASE + 0x0CU)
#define WWDG_CR      (BM_WWDG_BASE + 0x00U)
#define WWDG_CFR     (BM_WWDG_BASE + 0x04U)
#define WWDG_SR      (BM_WWDG_BASE + 0x08U)
#define DBGMCU_APB1F (BM_DBGMCU_BASE + 0x08U)

/* UT-WDG-04 (BM-WDG-01, BM-WDG-02, BM-WDG-03): bm_iwdg_start writes KR
 * 0xCCCC (start), 0x5555 (unlock), PR and RLR for the timeout, waits for
 * PVU and RVU to clear, then 0xAAAA (refresh), in that order; it reports
 * whether a hardware watchdog had already started the LSI; a timeout it
 * cannot reach is refused before any write; PVU stuck high is a bounded
 * timeout that still ends with a refresh. Only an LSI in 10 to 60 kHz is
 * taken for the reload. */
static void test_UT_WDG_04_iwdg_start(void)
{
    bm_iwdg_set_lsi_hz(BM_LSI_NOMINAL_HZ);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_iwdg_start(0U));
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_iwdg_start(40000U));
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());

    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_start(1000U));
    TEST_ASSERT_FALSE(bm_iwdg_hw_started());
    TEST_ASSERT_EQUAL(5, bm_fake_log_count());
    const uint32_t want_addr[5] = {IWDG_KR, IWDG_KR, IWDG_PR, IWDG_RLR, IWDG_KR};
    const uint32_t want_val[5] = {0xCCCCU, 0x5555U, 1U, 3999U, 0xAAAAU};
    for (size_t i = 0; i < 5U; i++) {
        TEST_ASSERT_EQUAL_HEX32(want_addr[i], bm_fake_log(i)->addr);
        TEST_ASSERT_EQUAL_HEX32(want_val[i], bm_fake_log(i)->value);
    }
    TEST_ASSERT_TRUE(bm_fake_reads_of(IWDG_SR) >= 1U); /* PVU and RVU checked before the refresh */

    /* Option-byte watchdog: the LSI was already running at reset. */
    bm_fake_put(RCC_CSR, BM_RCC_CSR_LSION | BM_RCC_CSR_LSIRDY);
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_start(1000U));
    TEST_ASSERT_TRUE(bm_iwdg_hw_started());

    /* Update flag stuck: bounded wait, then the refresh anyway. */
    bm_fake_put(IWDG_SR, BM_IWDG_SR_PVU);
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_iwdg_start(1000U));
    TEST_ASSERT_EQUAL_HEX32(0xAAAAU, bm_fake_log(bm_fake_log_count() - 1U)->value);
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_iwdg_wait_idle());
    bm_fake_put(IWDG_SR, 0U);
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_wait_idle());

    /* A measured LSI changes the reload; implausible values are ignored. */
    bm_iwdg_set_lsi_hz(5000U);
    bm_iwdg_set_lsi_hz(70000U);
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_start(1000U));
    TEST_ASSERT_EQUAL_UINT32(3999U, bm_fake_get(IWDG_RLR));
    bm_iwdg_set_lsi_hz(40000U);
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_start(1000U));
    TEST_ASSERT_EQUAL_UINT32(2U, bm_fake_get(IWDG_PR));     /* /16: 5000 ticks at /8 do not fit */
    TEST_ASSERT_EQUAL_UINT32(2499U, bm_fake_get(IWDG_RLR)); /* 1 s x 40 kHz / 16 - 1 */
    bm_iwdg_set_lsi_hz(BM_LSI_NOMINAL_HZ);

    bm_fake_log_clear();
    bm_iwdg_refresh();
    TEST_ASSERT_EQUAL(1, bm_fake_log_count());
    TEST_ASSERT_EQUAL_HEX32(0xAAAAU, bm_fake_log(0)->value);
}

static const uint32_t *s_hook_frame;
static uint32_t s_hook_exc;
static uint32_t s_hook_calls;

/* Replaces the weak default, as bm_diag does in the firmware. */
void bm_wwdg_early_hook(const uint32_t *frame, uint32_t exc_return)
{
    s_hook_frame = frame;
    s_hook_exc = exc_return;
    s_hook_calls++;
}

void bm_wwdg_isr(const uint32_t *frame, uint32_t exc_return);

/* UT-WDG-05 (BM-WDG-05, BM-WDG-06): bm_wwdg_start refuses a window outside
 * 0x40 to 0x7F, clocks the WWDG, writes CFR with WDGTB 3, the window and
 * EWI when asked, clears EWIF, enables the WWDG interrupt at level 2 only
 * with EWI, and arms last (CR WDGA with T = 0x7F); refresh reloads 0x7F;
 * the counter is CR T[6:0]. The early wake-up handler clears EWIF, passes
 * the stacked frame to the crash hook and does not refresh. */
static void test_UT_WDG_05_wwdg(void)
{
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_wwdg_start(0x3FU, true));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_wwdg_start(0x80U, true));
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());

    TEST_ASSERT_EQUAL(BM_OK, bm_wwdg_start(0x50U, true));
    TEST_ASSERT_TRUE(bm_fake_get(RCC_APB1ENR) & BM_RCC_APB1ENR_WWDGEN);
    TEST_ASSERT_EQUAL_HEX32((3UL << 7) | 0x50U | BM_WWDG_CFR_EWI, bm_fake_get(WWDG_CFR));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(WWDG_SR));
    TEST_ASSERT_TRUE(bm_fake_get(NVIC_ISER0) & BM_BIT(0)); /* WWDG is IRQ 0 */
    TEST_ASSERT_EQUAL_HEX32(0x20U, bm_fake_get(NVIC_IPR(0)) & 0xFFU);
    const long cfr = bm_fake_log_find(0, WWDG_CFR, 0, 0);
    const long arm = bm_fake_log_find(0, WWDG_CR, 0, 0);
    TEST_ASSERT_TRUE((cfr >= 0) && (arm > cfr));
    TEST_ASSERT_EQUAL_HEX32(BM_WWDG_CR_WDGA | 0x7FU, bm_fake_log((size_t)arm)->value);
    TEST_ASSERT_EQUAL(arm, (long)bm_fake_log_count() - 1); /* armed last */

    bm_test_reset();
    TEST_ASSERT_EQUAL(BM_OK, bm_wwdg_start(0x7FU, false));
    TEST_ASSERT_EQUAL_HEX32((3UL << 7) | 0x7FU, bm_fake_get(WWDG_CFR));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(NVIC_ISER0));

    bm_fake_put(WWDG_CR, BM_WWDG_CR_WDGA | 0x45U);
    TEST_ASSERT_EQUAL_UINT8(0x45U, bm_wwdg_counter());
    bm_wwdg_refresh();
    TEST_ASSERT_EQUAL_UINT8(0x7FU, bm_wwdg_counter());

    const uint32_t frame[8] = {0U, 1U, 2U, 3U, 12U, 0x08000101UL, 0x08000200UL, 0x01000000UL};
    bm_fake_put(WWDG_SR, BM_WWDG_SR_EWIF);
    bm_fake_log_clear();
    s_hook_calls = 0U;
    bm_wwdg_isr(frame, 0xFFFFFFF9UL);
    TEST_ASSERT_EQUAL_UINT32(1U, s_hook_calls);
    TEST_ASSERT_EQUAL_PTR(frame, s_hook_frame);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFF9UL, s_hook_exc);
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(WWDG_SR));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(WWDG_CR)); /* the reset is let through */
}

/* UT-WDG-06 (BM-WDG-04): the debug freeze sets and clears DBG_IWDG_STOP
 * and DBG_WWDG_STOP in DBGMCU_APB1_FZ without touching the other bits. */
static void test_UT_WDG_06_debug_freeze(void)
{
    bm_fake_put(DBGMCU_APB1F, BM_BIT(0) | BM_BIT(25));
    bm_wdg_debug_freeze(true);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(0) | BM_BIT(25) | BM_BIT(11) | BM_BIT(12), bm_fake_get(DBGMCU_APB1F));
    bm_wdg_debug_freeze(false);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(0) | BM_BIT(25), bm_fake_get(DBGMCU_APB1F));
}

#define ADC_SR        (BM_ADC1_BASE + 0x00U)
#define ADC_CR1       (BM_ADC1_BASE + 0x04U)
#define ADC_CR2       (BM_ADC1_BASE + 0x08U)
#define ADC_SMPR1     (BM_ADC1_BASE + 0x0CU)
#define ADC_SMPR2     (BM_ADC1_BASE + 0x10U)
#define ADC_SQR1      (BM_ADC1_BASE + 0x2CU)
#define ADC_SQR3      (BM_ADC1_BASE + 0x34U)
#define ADC_DR        (BM_ADC1_BASE + 0x4CU)
#define ADC_CCR       (BM_ADC_COMMON_BASE + 0x04U)
#define DMA2_HISR     (BM_DMA2_BASE + 0x04U)
#define DMA2_HIFCR    (BM_DMA2_BASE + 0x0CU)
#define DMA2_S4CR     (BM_DMA2_BASE + 0x10U + 0x18U * 4U)
#define DMA2_S4NDTR   (DMA2_S4CR + 0x04U)
#define DMA2_S4PAR    (DMA2_S4CR + 0x08U)
#define DMA2_S4M0AR   (DMA2_S4CR + 0x0CU)
#define CAL_WORD_VREF 0x1FFF7A28UL /* VREFINT_CAL in the upper half (0x1FFF7A2A) */
#define CAL_WORD_TS   0x1FFF7A2CUL /* TS_CAL1 low half, TS_CAL2 high half */

void ADC_IRQHandler(void);
void DMA2_Stream4_IRQHandler(void);

/* Lives in the same output section as the driver's scan buffer. */
static uint16_t s_probe[3] __attribute__((section(".dma_bss"), aligned(4)));

/* The driver's DMA buffer, recovered from the stream's M0AR. The register
 * holds the low 32 bits of the host address; the buffer shares .dma_bss
 * with s_probe, so the full address is the candidate nearest to it. */
static volatile uint16_t *adc_buf(void)
{
    const uint64_t probe = (uint64_t)(uintptr_t)s_probe;
    const uint64_t lo = bm_fake_get(DMA2_S4M0AR);
    uint64_t best = (probe & ~0xFFFFFFFFULL) | lo;
    const uint64_t up = best + 0x100000000ULL;
    const uint64_t down = best - 0x100000000ULL;
    const uint64_t d0 = (best > probe) ? (best - probe) : (probe - best);
    if (((up > probe) ? (up - probe) : (probe - up)) < d0) {
        best = up;
    } else if (((down > probe) ? (down - probe) : (probe - down)) < d0) {
        best = down;
    } else {
    }
    const uint64_t dist = (best > probe) ? (best - probe) : (probe - best);
    TEST_ASSERT_TRUE_MESSAGE(dist < 4096U, "scan buffer not next to the probe");
    s_probe[0] = 0U;
    return (volatile uint16_t *)(uintptr_t)best;
}

static void scan_done(uint16_t ts, uint16_t vref, uint16_t ext)
{
    volatile uint16_t *buf = adc_buf();
    buf[0] = ts;
    buf[1] = vref;
    buf[2] = ext;
    bm_fake_put(DMA2_HISR, BM_DMA_FLAG_TCIF); /* stream 4: flags at bit 0 */
    DMA2_Stream4_IRQHandler();
}

static bm_adc_result_t s_adc_r;
static void *s_adc_ctx;
static uint32_t s_adc_calls;

static void adc_cb(const bm_adc_result_t *r, void *ctx)
{
    s_adc_r = *r;
    s_adc_ctx = ctx;
    s_adc_calls++;
}

/* UT-ADC-03 (BM-ADC-01, BM-ADC-02, BM-ADC-03): bm_adc_init refuses 0 Hz,
 * clocks ADC1 and switches it off before changing the sequence, sets
 * ADCPRE /4 and TSVREFE in ADC_CCR, 480 cycles on IN16 and IN17 and 84 on
 * IN1, a 3-conversion scan IN16, IN17, IN1, SCAN with OVRIE, and TIM8 TRGO
 * rising (EXTSEL 1110, EXTEN 01) with DMA and DDS; it enables the DMA2
 * stream 4 and ADC interrupts at level 11. bm_adc_start configures DMA2
 * stream 4 channel 0 circular, 16-bit, from ADC1_DR into 3 samples, then
 * ADON, then TIM8 at 100 Hz from 168 MHz with TRGO on update, UG and CEN. */
static void test_UT_ADC_03_init_and_start(void)
{
    TEST_ASSERT_EQUAL(BM_CLK_OK, bm_clock_init()); /* TIMCLK2 168 MHz */
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_adc_init(0U, adc_cb, NULL));
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());
    bm_adc_result_t r;
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bm_adc_last(&r)); /* nothing converted yet */
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bm_adc_last(NULL));

    bm_fake_put(ADC_CR2, BM_ADC_CR2_ADON);
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_init(100U, adc_cb, &s_adc_calls));
    TEST_ASSERT_TRUE(bm_fake_get(RCC_APB2ENR) & BM_RCC_APB2ENR_ADC1EN);
    const long off = bm_fake_log_find(0, ADC_CR2, BM_ADC_CR2_ADON, 0U);
    const long seq = bm_fake_log_find(0, ADC_SQR3, 0, 0);
    TEST_ASSERT_TRUE((off >= 0) && (seq > off)); /* sequence changed with ADON = 0 */
    TEST_ASSERT_EQUAL_HEX32((1UL << 16) | BM_ADC_CCR_TSVREFE, bm_fake_get(ADC_CCR));
    TEST_ASSERT_EQUAL_HEX32((7UL << 18) | (7UL << 21), bm_fake_get(ADC_SMPR1));
    TEST_ASSERT_EQUAL_HEX32(4UL << 3, bm_fake_get(ADC_SMPR2));
    TEST_ASSERT_EQUAL_HEX32(2UL << 20, bm_fake_get(ADC_SQR1));
    TEST_ASSERT_EQUAL_HEX32(16UL | (17UL << 5) | (1UL << 10), bm_fake_get(ADC_SQR3));
    TEST_ASSERT_EQUAL_HEX32(BM_ADC_CR1_SCAN | BM_ADC_CR1_OVRIE, bm_fake_get(ADC_CR1));
    TEST_ASSERT_EQUAL_HEX32((0xEUL << 24) | (1UL << 28) | BM_ADC_CR2_DMA | BM_ADC_CR2_DDS, bm_fake_get(ADC_CR2));
    TEST_ASSERT_TRUE(bm_fake_get(NVIC_ISER0) & BM_BIT(18));           /* ADC */
    TEST_ASSERT_TRUE(bm_fake_get(NVIC_ISER0 + 4U) & BM_BIT(60 - 32)); /* DMA2 stream 4 */
    TEST_ASSERT_EQUAL_HEX32(0xB0UL << 16, bm_fake_get(NVIC_IPR(4)) & 0xFF0000UL);

    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_start());
    const uint32_t cr = bm_fake_get(DMA2_S4CR);
    TEST_ASSERT_TRUE(cr & BM_DMA_SCR_EN);
    TEST_ASSERT_TRUE(cr & BM_DMA_SCR_CIRC);
    TEST_ASSERT_TRUE(cr & BM_DMA_SCR_MINC);
    TEST_ASSERT_TRUE(cr & BM_DMA_SCR_TCIE);
    TEST_ASSERT_EQUAL_HEX32(0U, cr & (7UL << BM_DMA_SCR_CHSEL_Pos)); /* channel 0 */
    TEST_ASSERT_EQUAL_HEX32(0U, cr & (3UL << BM_DMA_SCR_DIR_Pos));   /* peripheral to memory */
    TEST_ASSERT_EQUAL_HEX32(1UL << BM_DMA_SCR_PSIZE_Pos, cr & (3UL << BM_DMA_SCR_PSIZE_Pos));
    TEST_ASSERT_EQUAL_HEX32(1UL << BM_DMA_SCR_MSIZE_Pos, cr & (3UL << BM_DMA_SCR_MSIZE_Pos));
    TEST_ASSERT_EQUAL_HEX32(1UL << BM_DMA_SCR_PL_Pos, cr & (3UL << BM_DMA_SCR_PL_Pos));
    TEST_ASSERT_EQUAL_UINT32(3U, bm_fake_get(DMA2_S4NDTR));
    TEST_ASSERT_EQUAL_HEX32((uint32_t)(uintptr_t)bm_fake_reg(ADC_DR), bm_fake_get(DMA2_S4PAR));
    (void)adc_buf(); /* M0AR holds the scan buffer next to the probe */
    const long dma_on = bm_fake_log_find(0, DMA2_S4CR, BM_DMA_SCR_EN, BM_DMA_SCR_EN);
    const long adon = bm_fake_log_find(0, ADC_CR2, BM_ADC_CR2_ADON, BM_ADC_CR2_ADON);
    const long tim_on = bm_fake_log_find(0, TIMR(BM_TIM8_BASE, T_CR1), BM_TIM_CR1_CEN, BM_TIM_CR1_CEN);
    TEST_ASSERT_TRUE((dma_on >= 0) && (adon > dma_on) && (tim_on > adon));
    TEST_ASSERT_TRUE(bm_fake_get(RCC_APB2ENR) & BM_RCC_APB2ENR_TIM8EN);
    const uint32_t psc = bm_fake_get(TIMR(BM_TIM8_BASE, T_PSC));
    const uint32_t arr = bm_fake_get(TIMR(BM_TIM8_BASE, T_ARR));
    TEST_ASSERT_EQUAL_UINT32(1680000UL, (psc + 1U) * (arr + 1U)); /* 168 MHz / 100 Hz */
    TEST_ASSERT_TRUE(arr <= 0xFFFFU);
    TEST_ASSERT_EQUAL_HEX32(2UL << 4, bm_fake_get(TIMR(BM_TIM8_BASE, T_CR2))); /* MMS 010 */
    TEST_ASSERT_TRUE(bm_fake_log_find(0, TIMR(BM_TIM8_BASE, T_EGR), BM_TIM_EGR_UG, BM_TIM_EGR_UG) < tim_on);

    TEST_ASSERT_EQUAL(BM_OK, bm_adc_stop());
    TEST_ASSERT_FALSE(bm_fake_get(TIMR(BM_TIM8_BASE, T_CR1)) & BM_TIM_CR1_CEN);
    TEST_ASSERT_FALSE(bm_fake_get(ADC_CR2) & BM_ADC_CR2_ADON);
    TEST_ASSERT_FALSE(bm_fake_get(DMA2_S4CR) & BM_DMA_SCR_EN);
}

/* UT-ADC-04 (BM-ADC-03, BM-ADC-04, BM-ADC-05, BM-ADC-07): each DMA
 * transfer-complete publishes one result with the next sequence number:
 * VDDA from VREFINT_CAL (0x1FFF7A2A), the temperature from TS_CAL1 and
 * TS_CAL2 (0x1FFF7A2C, 0x1FFF7A2E) scaled to 3.3 V, and the external
 * input in millivolts; a temperature outside -40 to 105 degC is counted
 * as a range warning; DMA errors are counted and half-transfer events
 * ignored. When the stream refuses circular mode (Renode 1.17), the scan
 * falls back to normal mode and re-arms the stream after each scan. */
static void test_UT_ADC_04_scan_results(void)
{
    TEST_ASSERT_EQUAL(BM_CLK_OK, bm_clock_init());
    bm_fake_put(CAL_WORD_VREF, 1500UL << 16);
    bm_fake_put(CAL_WORD_TS, 958UL | (1207UL << 16));
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_init(100U, adc_cb, &s_adc_calls));
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_start());
    bm_adc_stats_t st0;
    bm_adc_get_stats(&st0);
    s_adc_calls = 0U;
    bm_fake_log_clear();

    /* 1100 counts at 3.0 V: 43.5 degC; Vrefint 1650 with CAL 1500: 3.0 V;
     * 2048 counts of 3.0 V: 1500 mV. */
    scan_done(1100U, 1650U, 2048U);
    TEST_ASSERT_EQUAL_UINT32(1U, s_adc_calls);
    TEST_ASSERT_EQUAL_PTR(&s_adc_calls, s_adc_ctx);
    TEST_ASSERT_EQUAL_UINT32(1U, s_adc_r.seq);
    TEST_ASSERT_EQUAL_UINT16(3000U, s_adc_r.vdda_mv);
    TEST_ASSERT_EQUAL_INT16(435, s_adc_r.temp_c10);
    TEST_ASSERT_EQUAL_UINT16(1500U, s_adc_r.ext_mv);
    TEST_ASSERT_EQUAL_UINT16(1100U, s_adc_r.raw[0]);
    TEST_ASSERT_EQUAL_UINT16(1650U, s_adc_r.raw[1]);
    TEST_ASSERT_EQUAL_UINT16(2048U, s_adc_r.raw[2]);
    bm_adc_result_t last;
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_last(&last));
    TEST_ASSERT_EQUAL_UINT32(1U, last.seq);
    TEST_ASSERT_EQUAL_INT16(435, last.temp_c10);
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(DMA2_S4NDTR)); /* circular: not re-armed */

    /* A reading far above the TS_CAL2 point (about 890 degC): counted. */
    scan_done(4000U, 1650U, 0U);
    TEST_ASSERT_EQUAL_UINT32(2U, s_adc_r.seq);
    bm_adc_stats_t st;
    bm_adc_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(st0.scans + 2U, st.scans);
    TEST_ASSERT_EQUAL_UINT32(st0.range_warnings + 1U, st.range_warnings);

    /* Transfer error: counted, nothing published. Half transfer: ignored. */
    bm_fake_put(DMA2_HISR, BM_DMA_FLAG_TEIF);
    DMA2_Stream4_IRQHandler();
    bm_fake_put(DMA2_HISR, BM_DMA_FLAG_HTIF);
    DMA2_Stream4_IRQHandler();
    bm_adc_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(st0.dma_errors + 1U, st.dma_errors);
    TEST_ASSERT_EQUAL_UINT32(st0.scans + 2U, st.scans);
    TEST_ASSERT_EQUAL_UINT32(2U, s_adc_calls);
    bm_adc_get_stats(NULL);

    /* CIRC does not stick: normal mode, re-armed after each scan. */
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_stop());
    g_test_hw.dma_drop_mode = true;
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_init(100U, NULL, NULL));
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_start());
    TEST_ASSERT_FALSE(bm_fake_get(DMA2_S4CR) & BM_DMA_SCR_CIRC);
    TEST_ASSERT_TRUE(bm_fake_get(DMA2_S4CR) & BM_DMA_SCR_EN);
    bm_fake_log_clear();
    scan_done(958U, 1500U, 0U);
    TEST_ASSERT_EQUAL(1, bm_fake_log_writes_to(DMA2_S4NDTR));
    TEST_ASSERT_EQUAL_UINT32(3U, bm_fake_get(DMA2_S4NDTR));
    TEST_ASSERT_TRUE(bm_fake_get(DMA2_S4CR) & BM_DMA_SCR_EN);
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_last(&last));
    TEST_ASSERT_EQUAL_UINT32(1U, last.seq);      /* init restarts the sequence */
    TEST_ASSERT_EQUAL_INT16(300, last.temp_c10); /* TS_CAL1 at 3.3 V is 30.0 degC */
    TEST_ASSERT_EQUAL_UINT32(2U, s_adc_calls);   /* no callback registered */
}

/* UT-ADC-05 (BM-ADC-06): an overrun (ADC_SR OVR) stops TIM8, the ADC and
 * the DMA stream, clears OVR alone (rc_w0), counts the overrun and the
 * restart, and starts the scan again from the first channel; an ADC
 * interrupt without OVR changes nothing. */
static void test_UT_ADC_05_overrun(void)
{
    TEST_ASSERT_EQUAL(BM_CLK_OK, bm_clock_init());
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_init(100U, adc_cb, NULL));
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_start());
    bm_adc_stats_t st0;
    bm_adc_get_stats(&st0);

    bm_fake_put(ADC_SR, BM_ADC_SR_EOC);
    bm_fake_log_clear();
    ADC_IRQHandler();
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());

    bm_fake_put(ADC_SR, BM_ADC_SR_OVR | BM_ADC_SR_STRT);
    bm_fake_log_clear();
    ADC_IRQHandler();
    const long tim_off = bm_fake_log_find(0, TIMR(BM_TIM8_BASE, T_CR1), BM_TIM_CR1_CEN, 0U);
    const long adc_off = bm_fake_log_find(0, ADC_CR2, BM_ADC_CR2_ADON, 0U);
    const long dma_off = bm_fake_log_find(0, DMA2_S4CR, BM_DMA_SCR_EN, 0U);
    const long sr = bm_fake_log_find(0, ADC_SR, 0, 0);
    const long dma_on = bm_fake_log_find((size_t)(sr < 0 ? 0 : sr), DMA2_S4CR, BM_DMA_SCR_EN, BM_DMA_SCR_EN);
    const long adc_on = bm_fake_log_find((size_t)(sr < 0 ? 0 : sr), ADC_CR2, BM_ADC_CR2_ADON, BM_ADC_CR2_ADON);
    const long tim_on =
        bm_fake_log_find((size_t)(sr < 0 ? 0 : sr), TIMR(BM_TIM8_BASE, T_CR1), BM_TIM_CR1_CEN, BM_TIM_CR1_CEN);
    TEST_ASSERT_TRUE((tim_off >= 0) && (adc_off > tim_off) && (dma_off > adc_off) && (sr > dma_off));
    TEST_ASSERT_TRUE((dma_on > sr) && (adc_on > dma_on) && (tim_on > adc_on));
    TEST_ASSERT_EQUAL_HEX32(0x3FUL & ~BM_ADC_SR_OVR, bm_fake_log((size_t)sr)->value);
    bm_adc_stats_t st;
    bm_adc_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(st0.overruns + 1U, st.overruns);
    TEST_ASSERT_EQUAL_UINT32(st0.restarts + 1U, st.restarts);
    TEST_ASSERT_EQUAL(BM_OK, bm_adc_stop());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_TIM_01_psc_arr_sweep);
    RUN_TEST(test_UT_TIM_02_input_capture);
    RUN_TEST(test_UT_ADC_01_vdda);
    RUN_TEST(test_UT_ADC_02_temperature);
    RUN_TEST(test_UT_WDG_01_timing);
    RUN_TEST(test_UT_WDG_02_supervision);
    RUN_TEST(test_UT_TIM_03_pwm);
    RUN_TEST(test_UT_TIM_03_input_capture);
    RUN_TEST(test_UT_TIM_04_lsi_measure);
    RUN_TEST(test_UT_WDG_04_iwdg_start);
    RUN_TEST(test_UT_WDG_05_wwdg);
    RUN_TEST(test_UT_WDG_06_debug_freeze);
    RUN_TEST(test_UT_ADC_03_init_and_start);
    RUN_TEST(test_UT_ADC_04_scan_results);
    RUN_TEST(test_UT_ADC_05_overrun);
    return UNITY_END();
}
