/* SPDX-License-Identifier: Apache-2.0 */
/* UT-RTC-01, UT-RTC-02, UT-PWR-01: RTC BCD and calendar packing, the
 * double-read rule, the RSF wait, backup SRAM area headers, and the
 * Standby entry order of the ES0182 2.2.6 workaround. */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "bm_bkparea.h"
#include "bm_core_regs.h"
#include "bm_pwr.h"
#include "bm_regs.h"
#include "bm_pins.h"
#include "bm_rtc.h"
#include "test_support.h"

#define RTC_CR  (BM_RTC_BASE + 0x08U)
#define RTC_ISR (BM_RTC_BASE + 0x0CU)
#define PWR_CR  (BM_PWR_BASE + 0x00U)
#define PWR_CSR (BM_PWR_BASE + 0x04U)
#define SCB_SCR 0xE000ED10UL

static bool s_rsf_works;

static void rtc_hook(uint32_t addr, uint32_t value)
{
    bm_test_basic_write_hook(addr, value);
    if ((addr == RTC_ISR) && s_rsf_works && ((value & BM_RTC_ISR_RSF) == 0U)) {
        bm_fake_put(RTC_ISR, value | BM_RTC_ISR_RSF); /* shadow registers resynchronised */
    }
}

void setUp(void)
{
    bm_test_reset();
    s_rsf_works = true;
    bm_fake_set_write_hook(rtc_hook);
}

void tearDown(void)
{
}

/* UT-RTC-01: BCD conversion, pack and unpack, the double-read acceptance
 * rule (ES0182 2.9.2) and the RSF wait after Stop. */
static void test_UT_RTC_01_calendar(void)
{
    for (uint8_t v = 0U; v < 100U; v++) {
        TEST_ASSERT_EQUAL_UINT8(v, bm_bcd_to_bin(bm_bin_to_bcd(v)));
    }
    TEST_ASSERT_EQUAL_HEX8(0x59U, bm_bin_to_bcd(59U));
    const bm_rtc_time_t t = {23U, 59U, 58U, 0U, 31U, 12U, 2026U, 4U};
    uint32_t tr = 0U;
    uint32_t dr = 0U;
    bm_rtc_pack(&t, &tr, &dr);
    TEST_ASSERT_EQUAL_HEX32(0x00235958UL, tr);
    TEST_ASSERT_EQUAL_HEX32(0x00269231UL, dr); /* YY 26, WDU 4, MM 12, DD 31 */
    bm_rtc_time_t u;
    bm_rtc_unpack(tr, dr, 127U, 255U, &u); /* SS 127 of PREDIV_S 255: 0.5 s */
    TEST_ASSERT_EQUAL_UINT8(23U, u.h);
    TEST_ASSERT_EQUAL_UINT8(59U, u.m);
    TEST_ASSERT_EQUAL_UINT8(58U, u.s);
    TEST_ASSERT_EQUAL_UINT16(2026U, u.year);
    TEST_ASSERT_EQUAL_UINT8(12U, u.month);
    TEST_ASSERT_EQUAL_UINT8(31U, u.day);
    TEST_ASSERT_EQUAL_UINT8(4U, u.wday);
    TEST_ASSERT_EQUAL_UINT16(500U, u.ms);
    TEST_ASSERT_EQUAL_UINT32(255U, bm_rtc_prediv_s(32768U));
    TEST_ASSERT_EQUAL_UINT32(249U, bm_rtc_prediv_s(32000U));
    TEST_ASSERT_EQUAL_UINT32(132U, bm_rtc_prediv_s(17000U));

    const uint32_t a[3] = {tr, dr, 10U};
    uint32_t b[3] = {tr, dr, 10U};
    TEST_ASSERT_TRUE(bm_rtc_reads_match(a, b));
    b[0] = tr + 1U; /* the seconds moved between the two reads */
    TEST_ASSERT_FALSE(bm_rtc_reads_match(a, b));
    b[0] = tr;
    b[1] = dr + 1U;
    TEST_ASSERT_FALSE(bm_rtc_reads_match(a, b));

    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_resync());
    const long w = bm_fake_log_find(0, RTC_ISR, BM_RTC_ISR_RSF, 0U);
    TEST_ASSERT_TRUE(w >= 0); /* RSF cleared first */
    s_rsf_works = false;
    bm_fake_put(RTC_ISR, 0U);
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_rtc_resync()); /* bounded */

    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_rtc_set(NULL));
    const bm_rtc_time_t bad = {24U, 0U, 0U, 0U, 1U, 1U, 2026U, 1U};
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_rtc_set(&bad));
}

/* UT-RTC-02: random backup SRAM contents (first power-up) are detected and
 * cleared; a valid area survives; a single flipped bit is caught. */
static void test_UT_RTC_02_area_header(void)
{
    uint8_t area[256];
    srand(7);
    uint32_t detected = 0U;
    for (int trial = 0; trial < 1000; trial++) {
        for (size_t i = 0; i < sizeof area; i++) {
            area[i] = (uint8_t)rand();
        }
        if (!bm_bkp_area_valid(area, sizeof area, 0x50504131UL, 1U)) {
            detected++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(1000U, detected);
    TEST_ASSERT_FALSE(bm_bkp_area_open(area, sizeof area, 0x50504131UL, 1U, 32U));
    TEST_ASSERT_TRUE(bm_bkp_area_valid(area, sizeof area, 0x50504131UL, 1U));
    for (size_t i = sizeof(bm_bkp_area_hdr_t); i < sizeof area; i++) {
        TEST_ASSERT_EQUAL_UINT8(0U, area[i]);
    }
    area[sizeof(bm_bkp_area_hdr_t) + 3U] = 0x42U; /* owner writes, then seals */
    bm_bkp_area_seal(area);
    TEST_ASSERT_TRUE(bm_bkp_area_open(area, sizeof area, 0x50504131UL, 1U, 32U));
    TEST_ASSERT_EQUAL_UINT8(0x42U, area[sizeof(bm_bkp_area_hdr_t) + 3U]);
    area[sizeof(bm_bkp_area_hdr_t) + 5U] ^= 0x01U; /* a glitch */
    TEST_ASSERT_FALSE(bm_bkp_area_valid(area, sizeof area, 0x50504131UL, 1U));
    TEST_ASSERT_FALSE(bm_bkp_area_valid(area, sizeof area, 0x50504131UL, 2U)); /* wrong version */
    TEST_ASSERT_FALSE(bm_bkp_area_valid(area, 8U, 0x50504131UL, 1U));          /* too small */
}

static jmp_buf s_jb;

static void wfi_escape(void)
{
    longjmp(s_jb, 1);
}

static long find_after(long start, uint32_t addr, uint32_t mask, uint32_t expected)
{
    return bm_fake_log_find((size_t)((start < 0) ? 0 : start), addr, mask, expected);
}

/* UT-PWR-01: Standby entry follows disable sources, clear flags, re-enable
 * the chosen sources, then SLEEPDEEP and PDDS (ES0182 2.2.6). */
static void test_UT_PWR_01_standby_order(void)
{
    bm_fake_put(RTC_CR, BM_RTC_CR_WUTIE | BM_RTC_CR_WUTE | BM_RTC_CR_ALRAIE);
    bm_fake_put(RTC_ISR, BM_RTC_ISR_WUTF | BM_RTC_ISR_ALRAF);
    bm_fake_put(PWR_CSR, BM_PWR_CSR_EWUP | BM_PWR_CSR_WUF);
    g_fake_wfi_hook = wfi_escape;
    if (setjmp(s_jb) == 0) {
        bm_pwr_standby((uint32_t)BM_WAKE_RTC | (uint32_t)BM_WAKE_WKUP_PIN);
    }
    const long ewup_off = find_after(0, PWR_CSR, BM_PWR_CSR_EWUP, 0U);
    const long rtc_off = find_after(0, RTC_CR, BM_RTC_CR_WUTIE | BM_RTC_CR_ALRAIE, 0U);
    const long cwuf = find_after(0, PWR_CR, BM_PWR_CR_CWUF, BM_PWR_CR_CWUF);
    const long isr_clr = find_after(0, RTC_ISR, BM_RTC_ISR_WUTF | BM_RTC_ISR_ALRAF, 0U);
    const long rtc_on = find_after(rtc_off + 1, RTC_CR, BM_RTC_CR_WUTIE, BM_RTC_CR_WUTIE);
    const long ewup_on = find_after(ewup_off + 1, PWR_CSR, BM_PWR_CSR_EWUP, BM_PWR_CSR_EWUP);
    const long pdds = find_after(0, PWR_CR, BM_PWR_CR_PDDS, BM_PWR_CR_PDDS);
    const long deep = find_after(0, SCB_SCR, BM_SCB_SCR_SLEEPDEEP, BM_SCB_SCR_SLEEPDEEP);
    TEST_ASSERT_TRUE(ewup_off >= 0 && rtc_off >= 0 && cwuf >= 0 && isr_clr >= 0);
    TEST_ASSERT_TRUE(rtc_on >= 0 && ewup_on >= 0 && pdds >= 0 && deep >= 0);
    TEST_ASSERT_TRUE(ewup_off < cwuf && rtc_off < cwuf && rtc_off < isr_clr);
    TEST_ASSERT_TRUE(cwuf < rtc_on && isr_clr < rtc_on && cwuf < ewup_on && isr_clr < ewup_on);
    TEST_ASSERT_TRUE(rtc_on < pdds && ewup_on < pdds && ewup_on < deep);
    TEST_ASSERT_EQUAL(0U, bm_fake_get(RTC_CR) & BM_RTC_CR_ALRAIE); /* alarm not chosen */
    TEST_ASSERT_TRUE(g_fake_wfi_count >= 1U);
    TEST_ASSERT_EQUAL(1U, g_fake_primask);
}

/* UT-PWR-01 companion: Stop refuses to run with no wake-up source. */
static void test_UT_PWR_01_stop_needs_source(void)
{
    const bm_pwr_stop_cfg_t c = {false, false, 0U};
    uint32_t by = 0U;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_pwr_stop(&c, &by));
}

static void wfi_motion(void)
{
    bm_fake_put(BM_EXTI_BASE + 0x14U, BM_BIT(1)); /* EXTI PR1: PE1 rose */
}

/* UT-PWR-04 (BM-PWR-03): Stop with the accelerometer and UART wake sources
 * routes PE1 to EXTI 1 (rising) and PA3 to EXTI 3 (falling), unmasks both,
 * reports the accelerometer as the source and releases both lines after
 * the wake. */
static void test_UT_PWR_04_stop_arms_pin_wake_sources(void)
{
    g_fake_wfi_hook = wfi_motion;
    const bm_pwr_stop_cfg_t c = {true, false, (uint32_t)BM_WAKE_ACC | (uint32_t)BM_WAKE_UART};
    uint32_t by = 0U;
    TEST_ASSERT_EQUAL(BM_OK, bm_pwr_stop(&c, &by));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)BM_WAKE_ACC, by);
    const uint32_t exticr1 = bm_fake_get(BM_SYSCFG_BASE + 0x08U);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)BM_PORT_E, (exticr1 >> 4) & 0xFU);  /* line 1 on port E */
    TEST_ASSERT_EQUAL_UINT32((uint32_t)BM_PORT_A, (exticr1 >> 12) & 0xFU); /* line 3 on port A */
    TEST_ASSERT_TRUE(bm_fake_get(BM_EXTI_BASE + 0x08U) & BM_BIT(1));       /* RTSR1 */
    TEST_ASSERT_TRUE(bm_fake_get(BM_EXTI_BASE + 0x0CU) & BM_BIT(3));       /* FTSR3 */
    TEST_ASSERT_TRUE(bm_fake_log_find(0, BM_EXTI_BASE + 0x00U, BM_BIT(1) | BM_BIT(3), BM_BIT(1) | BM_BIT(3)) >= 0 ||
                     (bm_fake_log_find(0, BM_EXTI_BASE + 0x00U, BM_BIT(1), BM_BIT(1)) >= 0 &&
                      bm_fake_log_find(0, BM_EXTI_BASE + 0x00U, BM_BIT(3), BM_BIT(3)) >= 0));
    /* Released after the wake: both lines masked again. */
    TEST_ASSERT_EQUAL_UINT32(0U, bm_fake_get(BM_EXTI_BASE + 0x00U) & (BM_BIT(1) | BM_BIT(3)));
    /* PE1 (GPIOE at GPIOA + 0x1000) set to input: MODER bits 3:2 = 00. */
    TEST_ASSERT_EQUAL_UINT32(0U, (bm_fake_get(BM_GPIOA_BASE + 0x1000U + 0x00U) >> 2) & 3U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_RTC_01_calendar);
    RUN_TEST(test_UT_RTC_02_area_header);
    RUN_TEST(test_UT_PWR_01_standby_order);
    RUN_TEST(test_UT_PWR_01_stop_needs_source);
    RUN_TEST(test_UT_PWR_04_stop_arms_pin_wake_sources);
    return UNITY_END();
}
