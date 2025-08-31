/* SPDX-License-Identifier: Apache-2.0 */
/* UT-TIM-01, UT-TIM-02, UT-ADC-01, UT-ADC-02, UT-WDG-01, UT-WDG-02:
 * timer PSC/ARR search, input-capture processing, ADC calibration maths,
 * watchdog timing and the supervision helper. */
#include <stdbool.h>

#include "unity.h"

#include "bm_adc.h"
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
    TEST_ASSERT_EQUAL(BM_ERR_RANGE,
                      bm_ic_process(BM_TIM_SR_CC1IF | BM_TIM_SR_UIF, 10U, 5U, &ovf, &period, &high, &oc));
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_TIM_01_psc_arr_sweep);
    RUN_TEST(test_UT_TIM_02_input_capture);
    RUN_TEST(test_UT_ADC_01_vdda);
    RUN_TEST(test_UT_ADC_02_temperature);
    RUN_TEST(test_UT_WDG_01_timing);
    RUN_TEST(test_UT_WDG_02_supervision);
    return UNITY_END();
}
