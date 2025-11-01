/* SPDX-License-Identifier: Apache-2.0 */
/* UT-WDG-03, UT-RTC-03: the measured LSI reaches the IWDG reload and the
 * RTC prescaler (BM-WDG-02, BM-RTC-02); an out-of-range or failed
 * measurement leaves both on the nominal 32 kHz. */
#include <string.h>

#include "unity.h"

#include "bm_clock.h"
#include "bm_regs.h"
#include "bm_rtc.h"
#include "bm_sup.h"
#include "bm_wdg.h"
#include "regs_fake.h"
#include "test_support.h"

#define RCC_CSR   (BM_RCC_BASE + 0x74U)
#define RCC_BDCR  (BM_RCC_BASE + 0x70U)
#define TIM5_SR   (BM_TIM5_BASE + 0x10U)
#define TIM5_CCR4 (BM_TIM5_BASE + 0x40U)
#define IWDG_PR   (BM_IWDG_BASE + 0x04U)
#define IWDG_RLR  (BM_IWDG_BASE + 0x08U)
#define RTC_ISR   (BM_RTC_BASE + 0x0CU)
#define RTC_PRER  (BM_RTC_BASE + 0x10U)

static uint32_t s_lsi_hz;  /* the LSI the fake TIM5 sees */
static bool s_lsi_dead;    /* LSIRDY never sets */
static uint32_t s_capture; /* free-running TIM5 count at the last capture */

static void read_hook(uint32_t addr, uint32_t *value)
{
    if ((addr == RCC_CSR) && !s_lsi_dead && ((*value & BM_RCC_CSR_LSION) != 0U)) {
        *value |= BM_RCC_CSR_LSIRDY;
    } else if (addr == TIM5_SR) {
        *value |= BM_TIM_SR_CC4IF; /* a capture is always ready */
    } else if (addr == TIM5_CCR4) {
        s_capture += bm_clock_hz(BM_CLK_TIMCLK1) / s_lsi_hz;
        *value = s_capture;
    } else if (addr == RTC_ISR) {
        *value |= BM_RTC_ISR_INITF | BM_RTC_ISR_RSF; /* init mode and resync at once */
    } else {
    }
}

void setUp(void)
{
    bm_test_reset();
    bm_fake_set_read_hook(read_hook);
    s_lsi_hz = 32000U;
    s_lsi_dead = false;
    s_capture = 0U;
    bm_iwdg_set_lsi_hz(BM_LSI_NOMINAL_HZ);
    bm_rtc_set_lsi_hz(BM_LSI_NOMINAL_HZ);
}

void tearDown(void)
{
}

/* UT-WDG-03: a 41 kHz LSI gives the reload computed for 41 kHz. */
static void test_UT_WDG_03_measured_lsi_sets_iwdg_reload(void)
{
    s_lsi_hz = 41000U;
    uint32_t hz = 0U;
    TEST_ASSERT_EQUAL(BM_OK, bm_sup_lsi_calibrate(&hz));
    TEST_ASSERT_UINT32_WITHIN(41U, 41000U, hz); /* 0.1 percent */
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_start(1000U));
    bm_iwdg_cfg_t want;
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_calc(1000U, hz, &want));
    TEST_ASSERT_EQUAL_UINT32(want.pr, bm_fake_get(IWDG_PR));
    TEST_ASSERT_EQUAL_UINT32(want.rlr, bm_fake_get(IWDG_RLR));
    bm_iwdg_cfg_t nominal;
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_calc(1000U, BM_LSI_NOMINAL_HZ, &nominal));
    TEST_ASSERT_TRUE((want.rlr != nominal.rlr) || (want.pr != nominal.pr));
}

/* UT-RTC-03: with no LSE the RTC runs from the LSI and PREDIV_S comes from
 * the measured frequency (17 kHz gives 132, not the nominal 249). */
static void test_UT_RTC_03_measured_lsi_sets_rtc_prescaler(void)
{
    s_lsi_hz = 17000U;
    uint32_t hz = 0U;
    TEST_ASSERT_EQUAL(BM_OK, bm_sup_lsi_calibrate(&hz));
    const uint32_t saved = g_fake_cyccnt_step;
    g_fake_cyccnt_step = 1000000U; /* let the 2 s LSE start-up wait time out quickly */
    bm_rtc_src_t src = BM_RTC_SRC_NONE;
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_init(&src));
    g_fake_cyccnt_step = saved;
    TEST_ASSERT_EQUAL(BM_RTC_SRC_LSI, src);
    TEST_ASSERT_EQUAL_UINT32(bm_rtc_prediv_s(hz), bm_fake_get(RTC_PRER) & 0x7FFFU);
    TEST_ASSERT_EQUAL_UINT32(132U, bm_fake_get(RTC_PRER) & 0x7FFFU);
    TEST_ASSERT_EQUAL_UINT32(127U, (bm_fake_get(RTC_PRER) >> BM_RTC_PRER_PREDIV_A_Pos) & 0x7FU);
}

/* A reading outside 17 to 47 kHz is refused and the drivers stay nominal. */
static void test_UT_WDG_03_out_of_range_keeps_nominal(void)
{
    s_lsi_hz = 60000U;
    uint32_t hz = 1U;
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_sup_lsi_calibrate(&hz));
    TEST_ASSERT_EQUAL_UINT32(0U, hz);
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_start(1000U));
    bm_iwdg_cfg_t nominal;
    TEST_ASSERT_EQUAL(BM_OK, bm_iwdg_calc(1000U, BM_LSI_NOMINAL_HZ, &nominal));
    TEST_ASSERT_EQUAL_UINT32(nominal.rlr, bm_fake_get(IWDG_RLR));
}

/* No LSI at all: the measurement times out and nothing changes. */
static void test_UT_WDG_03_dead_lsi_keeps_nominal(void)
{
    s_lsi_dead = true;
    uint32_t hz = 1U;
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_sup_lsi_calibrate(&hz));
    TEST_ASSERT_EQUAL_UINT32(0U, hz);
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_sup_lsi_calibrate(NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_WDG_03_measured_lsi_sets_iwdg_reload);
    RUN_TEST(test_UT_RTC_03_measured_lsi_sets_rtc_prescaler);
    RUN_TEST(test_UT_WDG_03_out_of_range_keeps_nominal);
    RUN_TEST(test_UT_WDG_03_dead_lsi_keeps_nominal);
    return UNITY_END();
}
