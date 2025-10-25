/* SPDX-License-Identifier: Apache-2.0 */
/* UT-RTC-01, UT-RTC-02, UT-RTC-04 to UT-RTC-07, UT-PWR-01, UT-PWR-04: RTC
 * BCD and calendar packing, the double-read rule, the RSF wait, backup SRAM
 * area headers, the RTC initialisation, calendar, wake-up, alarm and
 * backup SRAM register sequences, the Standby entry order of the ES0182
 * 2.2.6 workaround and the Stop wake-up pins. */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "bm_bkp_map.h"
#include "bm_bkparea.h"
#include "bm_core_regs.h"
#include "bm_pwr.h"
#include "bm_regs.h"
#include "bm_exti.h"
#include "bm_pins.h"
#include "bm_rtc.h"
#include "test_support.h"

#define GPIOA_IDR  (BM_GPIOA_BASE + 0x10U)
#define GPIOD_IDR  (BM_GPIOA_BASE + 0xC00U + 0x10U)
#define GPIOE_IDR2 (BM_GPIOA_BASE + 0x1000U + 0x10U)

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
    bm_fake_put(GPIOA_IDR, BM_BIT(3)); /* UART RX idle high, INT2 low */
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

#define RTC_TR      (BM_RTC_BASE + 0x00U)
#define RTC_DR      (BM_RTC_BASE + 0x04U)
#define RTC_PRER    (BM_RTC_BASE + 0x10U)
#define RTC_WUTR    (BM_RTC_BASE + 0x14U)
#define RTC_ALRMAR  (BM_RTC_BASE + 0x1CU)
#define RTC_WPR     (BM_RTC_BASE + 0x24U)
#define RTC_SSR     (BM_RTC_BASE + 0x28U)
#define RCC_AHB1ENR (BM_RCC_BASE + 0x30U)
#define RCC_APB1ENR (BM_RCC_BASE + 0x40U)
#define RCC_BDCR    (BM_RCC_BASE + 0x70U)
#define RCC_CSR     (BM_RCC_BASE + 0x74U)
#define EXTI_IMR    (BM_EXTI_BASE + 0x00U)
#define EXTI_RTSR   (BM_EXTI_BASE + 0x08U)
#define EXTI_PR     (BM_EXTI_BASE + 0x14U)
#define NVIC_ISER0  0xE000E100UL
#define NVIC_ISPR0  0xE000E200UL
#define NVIC_IPR(n) (0xE000E400UL + 4U * (n))

void RTC_WKUP_IRQHandler(void);
void RTC_Alarm_IRQHandler(void);

/* What the fake backup domain does in response to writes. */
static bool s_lse_fitted;   /* LSERDY follows LSEON */
static bool s_lsi_ok;       /* LSIRDY follows LSION */
static bool s_initf_ok;     /* INITF follows INIT */
static bool s_wf_ok;        /* WUTWF and ALRAWF set while WUTE and ALRAE are 0 */
static bool s_brr_ok;       /* BRR follows BRE */
static long s_dbp_readback; /* log index of the first PWR_CR read with DBP set */

static void rtc_hw_hook(uint32_t addr, uint32_t value)
{
    rtc_hook(addr, value);
    if (addr == RTC_ISR) {
        const uint32_t v = bm_fake_get(RTC_ISR);
        const bool initf = ((value & BM_RTC_ISR_INIT) != 0U) && s_initf_ok;
        bm_fake_put(RTC_ISR, initf ? (v | BM_RTC_ISR_INITF) : (v & ~BM_RTC_ISR_INITF));
    } else if (addr == RTC_CR) {
        uint32_t v = bm_fake_get(RTC_ISR) & ~(BM_RTC_ISR_WUTWF | BM_RTC_ISR_ALRAWF);
        if (s_wf_ok && ((value & BM_RTC_CR_WUTE) == 0U)) {
            v |= BM_RTC_ISR_WUTWF;
        }
        if (s_wf_ok && ((value & BM_RTC_CR_ALRAE) == 0U)) {
            v |= BM_RTC_ISR_ALRAWF;
        }
        bm_fake_put(RTC_ISR, v);
    } else if (addr == RCC_BDCR) {
        const bool rdy = ((value & BM_RCC_BDCR_LSEON) != 0U) && s_lse_fitted;
        bm_fake_put(RCC_BDCR, rdy ? (value | BM_RCC_BDCR_LSERDY) : (value & ~BM_RCC_BDCR_LSERDY));
    } else if (addr == RCC_CSR) {
        const bool rdy = ((value & BM_RCC_CSR_LSION) != 0U) && s_lsi_ok;
        bm_fake_put(RCC_CSR, rdy ? (value | BM_RCC_CSR_LSIRDY) : (value & ~BM_RCC_CSR_LSIRDY));
    } else if (addr == PWR_CSR) {
        const bool rdy = ((value & BM_PWR_CSR_BRE) != 0U) && s_brr_ok;
        bm_fake_put(PWR_CSR, rdy ? (value | BM_PWR_CSR_BRR) : (value & ~BM_PWR_CSR_BRR));
    } else {
    }
}

#define READ_ORDER_MAX 64U
static uint32_t s_read_order[READ_ORDER_MAX];
static size_t s_read_n;
static uint32_t s_ssr_step; /* SSR counts down by this on every read */
static uint32_t s_tr_step;  /* TR moves on by this on every read */

static void rtc_read_hook(uint32_t addr, uint32_t *value)
{
    if ((addr == PWR_CR) && (s_dbp_readback < 0) && ((*value & BM_PWR_CR_DBP) != 0U)) {
        s_dbp_readback = (long)bm_fake_log_count();
    }
    if ((addr == RTC_SSR) || (addr == RTC_TR) || (addr == RTC_DR)) {
        if (s_read_n < READ_ORDER_MAX) {
            s_read_order[s_read_n++] = addr;
        }
        if ((addr == RTC_SSR) && (s_ssr_step != 0U)) {
            *value = bm_fake_get(RTC_SSR) - s_ssr_step;
            bm_fake_put(RTC_SSR, *value);
        }
        if ((addr == RTC_TR) && (s_tr_step != 0U)) {
            *value = bm_fake_get(RTC_TR) + s_tr_step;
            bm_fake_put(RTC_TR, *value);
        }
    }
}

static void rtc_hw_setup(void)
{
    s_lse_fitted = true;
    s_lsi_ok = true;
    s_initf_ok = true;
    s_wf_ok = true;
    s_brr_ok = true;
    s_dbp_readback = -1;
    s_read_n = 0U;
    s_ssr_step = 0U;
    s_tr_step = 0U;
    bm_fake_set_write_hook(rtc_hw_hook);
    bm_fake_set_read_hook(rtc_read_hook);
}

static uint32_t last_value(uint32_t addr)
{
    long last = -1;
    for (long i = bm_fake_log_find(0, addr, 0, 0); i >= 0; i = bm_fake_log_find((size_t)i + 1U, addr, 0, 0)) {
        last = i;
    }
    TEST_ASSERT_TRUE(last >= 0);
    return bm_fake_log((size_t)last)->value;
}

/* UT-RTC-04 (BM-RTC-01, BM-RTC-02, BM-RTC-03): first configuration with
 * a crystal. The backup domain is opened (PWREN, DBP, a PWR_CR read-back
 * before the first BDCR write) and reset (BDRST set then cleared); LSE
 * starts and is selected (RTCSEL 01) and RTCEN set; then WPR 0xCA, 0x53,
 * INIT and INITF, PRER written synchronous part first (0xFF) then with
 * PREDIV_A 127, TR and DR for 2026-01-01 00:00:00 (Thursday), 24-hour
 * format, INIT cleared and RSF awaited, and WPR 0xFF last. */
static void test_UT_RTC_04_init_lse(void)
{
    rtc_hw_setup();
    bm_rtc_src_t src = BM_RTC_SRC_NONE;
    bm_fake_put(RTC_CR, BM_RTC_CR_FMT);
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_init(&src));
    TEST_ASSERT_EQUAL(BM_RTC_SRC_LSE, src);
    TEST_ASSERT_EQUAL(BM_RTC_SRC_LSE, bm_rtc_source());

    TEST_ASSERT_TRUE(bm_fake_get(RCC_APB1ENR) & BM_RCC_APB1ENR_PWREN);
    TEST_ASSERT_TRUE(bm_fake_get(PWR_CR) & BM_PWR_CR_DBP);
    const long bdrst_on = bm_fake_log_find(0, RCC_BDCR, BM_RCC_BDCR_BDRST, BM_RCC_BDCR_BDRST);
    const long bdrst_off =
        bm_fake_log_find((size_t)(bdrst_on < 0 ? 0 : bdrst_on) + 1U, RCC_BDCR, BM_RCC_BDCR_BDRST, 0U);
    const long first_bdcr = bm_fake_log_find(0, RCC_BDCR, 0, 0);
    TEST_ASSERT_TRUE((s_dbp_readback >= 0) && (s_dbp_readback <= first_bdcr));
    TEST_ASSERT_TRUE((bdrst_on == first_bdcr) && (bdrst_off > bdrst_on));
    TEST_ASSERT_EQUAL_HEX32(BM_RCC_BDCR_LSEON | BM_RCC_BDCR_LSERDY | (1UL << 8) | BM_RCC_BDCR_RTCEN,
                            bm_fake_get(RCC_BDCR));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(RCC_CSR)); /* LSI not needed */

    const long ca = bm_fake_log_find(0, RTC_WPR, 0xFFU, 0xCAU);
    const long k53 = bm_fake_log_find(0, RTC_WPR, 0xFFU, 0x53U);
    const long init = bm_fake_log_find(0, RTC_ISR, BM_RTC_ISR_INIT, BM_RTC_ISR_INIT);
    const long prer = bm_fake_log_find(0, RTC_PRER, 0, 0);
    const long tr = bm_fake_log_find(0, RTC_TR, 0, 0);
    const long dr = bm_fake_log_find(0, RTC_DR, 0, 0);
    const long leave = bm_fake_log_find((size_t)(init < 0 ? 0 : init) + 1U, RTC_ISR, BM_RTC_ISR_INIT, 0U);
    TEST_ASSERT_TRUE((ca >= 0) && (k53 == ca + 1) && (init > k53) && (prer > init) && (tr > prer) && (dr > tr));
    TEST_ASSERT_TRUE(leave > dr);
    TEST_ASSERT_EQUAL(2, bm_fake_log_writes_to(RTC_PRER));
    TEST_ASSERT_EQUAL_HEX32(0x000000FFUL, bm_fake_log((size_t)prer)->value);
    TEST_ASSERT_EQUAL_HEX32(0x007F00FFUL, bm_fake_get(RTC_PRER));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(RTC_TR));
    TEST_ASSERT_EQUAL_HEX32(0x00268101UL, bm_fake_get(RTC_DR));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(RTC_CR) & BM_RTC_CR_FMT);
    TEST_ASSERT_EQUAL_HEX32(0xFFU, last_value(RTC_WPR));
    TEST_ASSERT_TRUE(bm_fake_log_find((size_t)leave, RTC_WPR, 0xFFU, 0xFFU) > leave);
    TEST_ASSERT_TRUE(bm_fake_get(RTC_ISR) & BM_RTC_ISR_RSF);
}

/* UT-RTC-04 (BM-RTC-02, BM-RTC-03): an RTC already running from LSI or LSE
 * keeps its time and prescaler (no BDRST, no WPR unlock); from LSI the
 * LSI is restarted, because it is not in the backup domain. An RTC on any
 * other clock (RTCSEL 11, HSE) is reconfigured. No crystal and no LSI is a
 * bounded timeout that leaves the RTC disabled; INITF never rising is a
 * timeout that still relocks the write protection. */
static void test_UT_RTC_04_init_paths(void)
{
    rtc_hw_setup();
    bm_rtc_src_t src = BM_RTC_SRC_NONE;
    bm_fake_put(RCC_BDCR, BM_RCC_BDCR_RTCEN | (2UL << 8));
    bm_fake_put(RTC_PRER, 0x007F0084UL);
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_init(&src));
    TEST_ASSERT_EQUAL(BM_RTC_SRC_LSI, src);
    TEST_ASSERT_TRUE(bm_fake_get(RCC_CSR) & BM_RCC_CSR_LSION);
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(RCC_BDCR));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(RTC_WPR));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(RTC_PRER));
    /* The kept PREDIV_S (132) scales the subseconds: SS 66 is 0.496 s. */
    bm_fake_put(RTC_SSR, 66U);
    bm_rtc_time_t t;
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_get(&t));
    TEST_ASSERT_EQUAL_UINT16(496U, t.ms);

    /* Running from LSE, no output pointer. */
    bm_test_reset();
    rtc_hw_setup();
    bm_fake_put(RCC_BDCR, BM_RCC_BDCR_RTCEN | (1UL << 8));
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_init(NULL));
    TEST_ASSERT_EQUAL(BM_RTC_SRC_LSE, bm_rtc_source());
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(RCC_CSR));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(RCC_BDCR));

    /* Enabled on HSE: reset and moved to LSE. */
    bm_test_reset();
    rtc_hw_setup();
    bm_fake_put(RCC_BDCR, BM_RCC_BDCR_RTCEN | (3UL << 8));
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_init(&src));
    TEST_ASSERT_EQUAL(BM_RTC_SRC_LSE, src);
    TEST_ASSERT_TRUE(bm_fake_log_find(0, RCC_BDCR, BM_RCC_BDCR_BDRST, BM_RCC_BDCR_BDRST) >= 0);
    TEST_ASSERT_EQUAL_HEX32(1UL << 8, bm_fake_get(RCC_BDCR) & BM_RCC_BDCR_RTCSEL_Msk);

    /* No crystal and a dead LSI. */
    bm_test_reset();
    rtc_hw_setup();
    s_lse_fitted = false;
    s_lsi_ok = false;
    const uint32_t step = g_fake_cyccnt_step;
    g_fake_cyccnt_step = 1000000U; /* the 2 s LSE start-up wait ends quickly */
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_rtc_init(&src));
    g_fake_cyccnt_step = step;
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(RCC_BDCR) & (BM_RCC_BDCR_LSEON | BM_RCC_BDCR_RTCEN));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(RTC_WPR));

    /* INITF never rises. */
    bm_test_reset();
    rtc_hw_setup();
    s_initf_ok = false;
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_rtc_init(&src));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(RTC_PRER));
    TEST_ASSERT_EQUAL_HEX32(0xFFU, last_value(RTC_WPR));
}

/* UT-RTC-05 (BM-RTC-04, BM-RTC-05): bm_rtc_get reads SSR, TR, DR in that
 * order, twice, and returns the first pair that matches; when only the
 * subsecond counter keeps moving it accepts the second read's date and
 * time; when TR keeps moving it gives up with BM_ERR_STATE after four
 * pairs. bm_rtc_set refuses each out-of-range field before any write and
 * otherwise writes TR and DR inside init mode with the protection open. */
static void test_UT_RTC_05_calendar_registers(void)
{
    rtc_hw_setup();
    bm_fake_put(RCC_BDCR, BM_RCC_BDCR_RTCEN | (1UL << 8));
    bm_fake_put(RTC_PRER, 0x007F00FFUL);
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_init(NULL)); /* PREDIV_S 255 */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_rtc_get(NULL));

    bm_fake_put(RTC_TR, 0x00235958UL);
    bm_fake_put(RTC_DR, 0x00269231UL);
    bm_fake_put(RTC_SSR, 127U);
    s_read_n = 0U;
    bm_rtc_time_t t;
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_get(&t));
    TEST_ASSERT_EQUAL_size_t(6U, s_read_n); /* one matching pair */
    const uint32_t order[6] = {RTC_SSR, RTC_TR, RTC_DR, RTC_SSR, RTC_TR, RTC_DR};
    TEST_ASSERT_EQUAL_HEX32_ARRAY(order, s_read_order, 6);
    TEST_ASSERT_EQUAL_UINT8(23U, t.h);
    TEST_ASSERT_EQUAL_UINT8(59U, t.m);
    TEST_ASSERT_EQUAL_UINT8(58U, t.s);
    TEST_ASSERT_EQUAL_UINT16(500U, t.ms);
    TEST_ASSERT_EQUAL_UINT8(31U, t.day);
    TEST_ASSERT_EQUAL_UINT8(12U, t.month);
    TEST_ASSERT_EQUAL_UINT16(2026U, t.year);
    TEST_ASSERT_EQUAL_UINT8(4U, t.wday);

    /* SSR moves between every two reads: the date and time still agree. */
    s_ssr_step = 1U;
    s_read_n = 0U;
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_get(&t));
    TEST_ASSERT_EQUAL_size_t(24U, s_read_n); /* four pairs */
    TEST_ASSERT_EQUAL_UINT8(58U, t.s);
    TEST_ASSERT_EQUAL_UINT16(((255U - (127U - 8U)) * 1000U) / 256U, t.ms); /* the last SSR read */
    s_ssr_step = 0U;

    /* TR moves on every read: no consistent pair. */
    s_tr_step = 1U;
    t.h = 99U;
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bm_rtc_get(&t));
    TEST_ASSERT_EQUAL_UINT8(99U, t.h); /* not written */
    s_tr_step = 0U;

    /* A subsecond count above PREDIV_S (after a shift) reads as 0 ms. */
    bm_rtc_unpack(0U, 0x00010101UL, 300U, 255U, &t);
    TEST_ASSERT_EQUAL_UINT16(0U, t.ms);

    const bm_rtc_time_t good = {14U, 5U, 9U, 0U, 15U, 6U, 2031U, 7U};
    const struct {
        uint8_t field;
        uint32_t value;
    } bad[] = {{0, 24U}, {1, 60U}, {2, 60U}, {3, 0U}, {3, 13U}, {4, 0U}, {4, 32U}, {5, 1999U}, {5, 2100U}};
    bm_fake_log_clear();
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        bm_rtc_time_t b = good;
        switch (bad[i].field) {
        case 0:
            b.h = (uint8_t)bad[i].value;
            break;
        case 1:
            b.m = (uint8_t)bad[i].value;
            break;
        case 2:
            b.s = (uint8_t)bad[i].value;
            break;
        case 3:
            b.month = (uint8_t)bad[i].value;
            break;
        case 4:
            b.day = (uint8_t)bad[i].value;
            break;
        default:
            b.year = (uint16_t)bad[i].value;
            break;
        }
        TEST_ASSERT_EQUAL_MESSAGE(BM_ERR_BADARG, bm_rtc_set(&b), "bad field accepted");
    }
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());

    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_set(&good));
    TEST_ASSERT_EQUAL_HEX32(0x00140509UL, bm_fake_get(RTC_TR));
    TEST_ASSERT_EQUAL_HEX32(0x0031E615UL, bm_fake_get(RTC_DR)); /* 31, Sunday, 06, 15 */
    const long k53 = bm_fake_log_find(0, RTC_WPR, 0xFFU, 0x53U);
    const long init = bm_fake_log_find(0, RTC_ISR, BM_RTC_ISR_INIT, BM_RTC_ISR_INIT);
    const long tr = bm_fake_log_find(0, RTC_TR, 0, 0);
    const long leave = bm_fake_log_find((size_t)(init < 0 ? 0 : init) + 1U, RTC_ISR, BM_RTC_ISR_INIT, 0U);
    TEST_ASSERT_TRUE((k53 >= 0) && (init > k53) && (tr > init) && (leave > tr));
    TEST_ASSERT_EQUAL_HEX32(0xFFU, last_value(RTC_WPR));
    TEST_ASSERT_TRUE(bm_fake_get(PWR_CR) & BM_PWR_CR_DBP);

    s_initf_ok = false;
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_rtc_set(&good));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(RTC_TR));
    TEST_ASSERT_EQUAL_HEX32(0xFFU, last_value(RTC_WPR));
}

/* UT-RTC-06 (BM-RTC-06): the wake-up timer takes 1 to 65536 s: with WUTE
 * and WUTIE off and WUTWF set it writes WUTR = s - 1, selects ck_spre
 * (WUCKSEL 1xx), clears WUTF and enables WUTIE and WUTE, relocks, routes
 * EXTI 22 on the rising edge and enables RTC_WKUP at level 12. Alarm A at
 * hh:mm:ss every day writes ALRMAR with MSK4 and BCD fields under ALRAWF,
 * enables ALRAE and ALRAIE, routes EXTI 17 and enables RTC_Alarm. A write
 * flag that never sets is a timeout with nothing routed. The handlers
 * clear their flag, count, and clear the EXTI line. */
static void test_UT_RTC_06_wakeup_and_alarm(void)
{
    rtc_hw_setup();
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_rtc_wakeup_every(0U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_rtc_wakeup_every(65537U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_rtc_alarm_a(24U, 0U, 0U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_rtc_alarm_a(0U, 60U, 0U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_rtc_alarm_a(0U, 0U, 60U));
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());

    bm_fake_put(RTC_ISR, BM_RTC_ISR_WUTF);
    bm_fake_put(RTC_CR, BM_RTC_CR_WUTE | BM_RTC_CR_WUTIE | 3U);
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_wakeup_every(60U));
    const long off = bm_fake_log_find(0, RTC_CR, BM_RTC_CR_WUTE | BM_RTC_CR_WUTIE, 0U);
    const long wutr = bm_fake_log_find(0, RTC_WUTR, 0, 0);
    const long on = bm_fake_log_find(0, RTC_CR, BM_RTC_CR_WUTE | BM_RTC_CR_WUTIE, BM_RTC_CR_WUTE | BM_RTC_CR_WUTIE);
    TEST_ASSERT_TRUE((off >= 0) && (wutr > off) && (on > wutr));
    TEST_ASSERT_EQUAL_UINT32(59U, bm_fake_get(RTC_WUTR));
    TEST_ASSERT_EQUAL_HEX32(BM_RTC_CR_WUTE | BM_RTC_CR_WUTIE | BM_RTC_CR_WUCKSEL_SPRE, bm_fake_get(RTC_CR));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(RTC_ISR) & BM_RTC_ISR_WUTF);
    TEST_ASSERT_EQUAL_HEX32(0xFFU, last_value(RTC_WPR));
    TEST_ASSERT_TRUE(bm_fake_get(EXTI_RTSR) & BM_BIT(22));
    TEST_ASSERT_TRUE(bm_fake_get(EXTI_IMR) & BM_BIT(22));
    TEST_ASSERT_TRUE(bm_fake_get(NVIC_ISER0) & BM_BIT(3)); /* RTC_WKUP is IRQ 3 */
    TEST_ASSERT_EQUAL_HEX32(0xC0UL << 24, bm_fake_get(NVIC_IPR(0)) & 0xFF000000UL);
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_wakeup_every(65536U));
    TEST_ASSERT_EQUAL_UINT32(0xFFFFU, bm_fake_get(RTC_WUTR));

    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_wakeup_stop());
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(RTC_CR) & (BM_RTC_CR_WUTE | BM_RTC_CR_WUTIE));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(EXTI_IMR) & BM_BIT(22));

    const size_t mark = bm_fake_log_count();
    TEST_ASSERT_EQUAL(BM_OK, bm_rtc_alarm_a(7U, 30U, 15U));
    TEST_ASSERT_EQUAL_HEX32(0x80073015UL, bm_fake_get(RTC_ALRMAR));
    TEST_ASSERT_EQUAL_HEX32(BM_RTC_CR_ALRAE | BM_RTC_CR_ALRAIE,
                            bm_fake_get(RTC_CR) & (BM_RTC_CR_ALRAE | BM_RTC_CR_ALRAIE));
    const long aoff = bm_fake_log_find(mark, RTC_CR, BM_RTC_CR_ALRAE | BM_RTC_CR_ALRAIE, 0U);
    const long alrmar = bm_fake_log_find(mark, RTC_ALRMAR, 0, 0);
    const long aon =
        bm_fake_log_find(mark, RTC_CR, BM_RTC_CR_ALRAE | BM_RTC_CR_ALRAIE, BM_RTC_CR_ALRAE | BM_RTC_CR_ALRAIE);
    TEST_ASSERT_TRUE((aoff >= 0) && (alrmar > aoff) && (aon > alrmar));
    TEST_ASSERT_TRUE(bm_fake_get(EXTI_RTSR) & BM_BIT(17));
    TEST_ASSERT_TRUE(bm_fake_get(EXTI_IMR) & BM_BIT(17));
    TEST_ASSERT_TRUE(bm_fake_get(NVIC_ISER0 + 4U) & BM_BIT(41 - 32)); /* RTC_Alarm is IRQ 41 */
    TEST_ASSERT_EQUAL_HEX32(0xC0UL << 8, bm_fake_get(NVIC_IPR(10)) & 0xFF00UL);

    /* Write flags never set: bounded, nothing programmed or routed. */
    bm_test_reset();
    rtc_hw_setup();
    s_wf_ok = false;
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_rtc_wakeup_every(10U));
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_rtc_alarm_a(1U, 2U, 3U));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(RTC_WUTR) + bm_fake_log_writes_to(RTC_ALRMAR));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(EXTI_IMR));
    TEST_ASSERT_EQUAL_HEX32(0xFFU, last_value(RTC_WPR));

    /* Handlers. */
    const uint32_t wk = bm_rtc_wakeup_count();
    const uint32_t al = bm_rtc_alarm_count();
    bm_fake_put(RTC_ISR, BM_RTC_ISR_WUTF | BM_RTC_ISR_RSF);
    bm_fake_log_clear();
    RTC_WKUP_IRQHandler();
    TEST_ASSERT_EQUAL_UINT32(wk + 1U, bm_rtc_wakeup_count());
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(RTC_ISR) & BM_RTC_ISR_WUTF);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(22), last_value(EXTI_PR));
    bm_rtc_wkup_isr(); /* no flag: not counted, line still cleared */
    TEST_ASSERT_EQUAL_UINT32(wk + 1U, bm_rtc_wakeup_count());
    TEST_ASSERT_EQUAL(2, bm_fake_log_writes_to(EXTI_PR));

    bm_fake_put(RTC_ISR, BM_RTC_ISR_ALRAF | BM_RTC_ISR_RSF);
    bm_fake_log_clear();
    RTC_Alarm_IRQHandler();
    TEST_ASSERT_EQUAL_UINT32(al + 1U, bm_rtc_alarm_count()); /* once, though checked twice */
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(RTC_ISR) & BM_RTC_ISR_ALRAF);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(17), last_value(EXTI_PR));
    TEST_ASSERT_TRUE(bm_fake_reads_of(RTC_ISR) >= 2U);
}

/* UT-RTC-07 (BM-RTC-07, BM-RTC-08): the backup SRAM is clocked
 * (BKPSRAMEN) with the backup domain open, the backup regulator enabled
 * (PWR_CSR BRE) and BRR awaited within a bound; the four areas of the
 * shared map are returned at their offsets with their lengths, inside the
 * 4 KB, without overlap; an unknown area is NULL. */
static void test_UT_RTC_07_backup_sram(void)
{
    rtc_hw_setup();
    s_brr_ok = false;
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_bkpsram_init());
    TEST_ASSERT_TRUE(bm_fake_get(RCC_AHB1ENR) & BM_RCC_AHB1ENR_BKPSRAMEN);
    TEST_ASSERT_TRUE(bm_fake_get(PWR_CR) & BM_PWR_CR_DBP);
    TEST_ASSERT_TRUE(bm_fake_get(PWR_CSR) & BM_PWR_CSR_BRE);
    s_brr_ok = true;
    TEST_ASSERT_EQUAL(BM_OK, bm_bkpsram_init());

    size_t len[4];
    uint8_t *a[4];
    for (uint32_t i = 0U; i < 4U; i++) {
        a[i] = (uint8_t *)bm_bkpsram_area(i, &len[i]);
        TEST_ASSERT_NOT_NULL(a[i]);
    }
    const uint8_t *base = (const uint8_t *)bm_fake_reg(BM_BKPSRAM_BASE_ADDR);
    TEST_ASSERT_EQUAL_PTR(base + BM_BKPSRAM_MAILBOX_OFF, a[0]);
    TEST_ASSERT_EQUAL_PTR(base + BM_BKPSRAM_CRASH_OFF, a[1]);
    TEST_ASSERT_EQUAL_PTR(base + BM_BKPSRAM_LOG_OFF, a[2]);
    TEST_ASSERT_EQUAL_PTR(base + BM_BKPSRAM_APP_OFF, a[3]);
    TEST_ASSERT_EQUAL_size_t(BM_BKPSRAM_MAILBOX_LEN, len[0]);
    TEST_ASSERT_EQUAL_size_t(BM_BKPSRAM_CRASH_LEN, len[1]);
    TEST_ASSERT_EQUAL_size_t(BM_BKPSRAM_LOG_LEN, len[2]);
    TEST_ASSERT_EQUAL_size_t(BM_BKPSRAM_APP_LEN, len[3]);
    for (uint32_t i = 0U; i < 3U; i++) {
        TEST_ASSERT_TRUE(a[i] + len[i] <= a[i + 1U]);
    }
    TEST_ASSERT_TRUE((size_t)(a[3] + len[3] - base) <= (size_t)BM_BKPSRAM_SIZE);
    TEST_ASSERT_NOT_NULL(bm_bkpsram_area(2U, NULL));
    size_t untouched = 99U;
    TEST_ASSERT_NULL(bm_bkpsram_area(4U, &untouched));
    TEST_ASSERT_EQUAL_size_t(99U, untouched);
}

#define EXTI_IMR   (BM_EXTI_BASE + 0x00U)
#define EXTI_RTSR  (BM_EXTI_BASE + 0x08U)
#define EXTI_FTSR  (BM_EXTI_BASE + 0x0CU)
#define EXTI_SWIER (BM_EXTI_BASE + 0x10U)
#define EXTI_PR    (BM_EXTI_BASE + 0x14U)
#define SYSCFG_CR1 (BM_SYSCFG_BASE + 0x08U)
#define GPIOE_IDR  (BM_GPIOA_BASE + 0x1000U + 0x10U)

static uint32_t s_wfi_pr;     /* EXTI PR bits the wake source raises */
static bool s_int1_high;      /* PE0 level when the core wakes */
static uint32_t s_lent_cr1;   /* SYSCFG_EXTICR1 seen while in Stop */
static uint32_t s_lent_edges; /* RTSR0 | FTSR0 << 1 seen while in Stop */
static int s_owner_calls;

static void owner_cb(uint8_t line, void *ctx)
{
    (void)line;
    (void)ctx;
    s_owner_calls++;
}

static void wfi_lent(void)
{
    s_lent_cr1 = bm_fake_get(SYSCFG_CR1);
    s_lent_edges = (bm_fake_get(EXTI_RTSR) & 1U) | ((bm_fake_get(EXTI_FTSR) & 1U) << 1);
    bm_fake_put(EXTI_PR, s_wfi_pr);
    bm_fake_put(GPIOE_IDR, s_int1_high ? 1U : 0U);
}

/* UT-PWR-05 (BM-PWR-03, time-shared EXTI 0): with the CAN wake source,
 * bm_pwr_stop lends EXTI 0 from the accelerometer INT1 (PE0, rising) to
 * CAN1 RX (PD0, falling) for the Stop and gives it back before interrupts
 * run, whatever woke the core; a latched INT1 is replayed once through a
 * software pending flag and the NVIC (never SWIER, difference 32);
 * the owner callback is back; BM-IRQ-05 still refuses a second port. */
static void test_UT_PWR_05_can_wake_lends_exti0(void)
{
    static const struct {
        uint32_t source;
        uint32_t pr;
    } cases[] = {
        {(uint32_t)BM_WAKE_CAN, BM_BIT(0)},  {(uint32_t)BM_WAKE_RTC, BM_BIT(22)},   {(uint32_t)BM_WAKE_ACC, BM_BIT(1)},
        {(uint32_t)BM_WAKE_UART, BM_BIT(3)}, {(uint32_t)BM_WAKE_ALARM, BM_BIT(17)},
    };
    for (size_t k = 0U; k < sizeof cases / sizeof cases[0]; k++) {
        for (int level = 0; level < 2; level++) {
            bm_test_reset();
            TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(0U, BM_PORT_E, BM_EXTI_RISING, owner_cb, NULL));
            s_owner_calls = 0;
            s_wfi_pr = cases[k].pr;
            s_int1_high = level != 0;
            g_fake_wfi_hook = wfi_lent;
            bm_fake_put(GPIOA_IDR, BM_BIT(3)); /* UART RX idle */
            bm_fake_put(GPIOD_IDR, BM_BIT(0)); /* CAN RX recessive */
            bm_fake_put(GPIOE_IDR2, 0U);       /* INT1 and INT2 low */
            const bm_pwr_stop_cfg_t c = {true, false, (uint32_t)BM_WAKE_CAN | cases[k].source};
            uint32_t by = 0U;
            TEST_ASSERT_EQUAL(BM_OK, bm_pwr_stop(&c, &by));
            /* during the Stop: line 0 on port D, falling edge only */
            TEST_ASSERT_EQUAL_UINT32((uint32_t)BM_PORT_D, s_lent_cr1 & 0xFU);
            TEST_ASSERT_EQUAL_UINT32(2U, s_lent_edges);
            /* the right source, the CAN bit only for a CAN edge */
            TEST_ASSERT_EQUAL_UINT32(cases[k].source, by);
            /* afterwards: PE0 again, rising, unmasked, pending cleared */
            TEST_ASSERT_EQUAL_UINT32((uint32_t)BM_PORT_E, bm_fake_get(SYSCFG_CR1) & 0xFU);
            TEST_ASSERT_EQUAL_UINT32(1U, bm_fake_get(EXTI_RTSR) & 1U);
            TEST_ASSERT_EQUAL_UINT32(0U, bm_fake_get(EXTI_FTSR) & 1U);
            TEST_ASSERT_EQUAL_UINT32(1U, bm_fake_get(EXTI_IMR) & 1U);
            TEST_ASSERT_TRUE(bm_fake_log_find(0, EXTI_PR, 1U, 1U) >= 0);
            /* never through SWIER; a latched INT1 pends the EXTI0 vector
             * (NVIC ISPR0 bit 6) and is served once without a PR bit */
            TEST_ASSERT_TRUE(bm_fake_log_find(0, EXTI_SWIER, 1U, 1U) < 0);
            const long ispr = bm_fake_log_find(0, NVIC_ISPR0, BM_BIT(6), BM_BIT(6));
            bm_fake_put(EXTI_PR, 0U);
            bm_exti_dispatch(1U);
            if (level != 0) {
                TEST_ASSERT_TRUE(ispr >= 0);
                TEST_ASSERT_EQUAL_INT(1, s_owner_calls);
            } else {
                TEST_ASSERT_TRUE(ispr < 0);
                TEST_ASSERT_EQUAL_INT(0, s_owner_calls);
            }
            bm_exti_dispatch(1U); /* served once only */
            TEST_ASSERT_EQUAL_INT((level != 0) ? 1 : 0, s_owner_calls);
            /* the owner's callback is back for real edges */
            bm_fake_put(EXTI_PR, 1U);
            bm_exti_dispatch(1U);
            TEST_ASSERT_EQUAL_INT((level != 0) ? 2 : 1, s_owner_calls);
            /* BM-IRQ-05: an accidental second port is still refused */
            TEST_ASSERT_EQUAL(BM_ERR_BUSY, bm_exti_config(0U, BM_PORT_D, BM_EXTI_FALLING, NULL, NULL));
        }
    }
    /* a line with no owner: lent and then released */
    bm_exti_release(0U); /* the driver remembers owners across bm_test_reset() */
    bm_test_reset();
    s_wfi_pr = BM_BIT(0);
    s_int1_high = false;
    g_fake_wfi_hook = wfi_lent;
    bm_fake_put(GPIOD_IDR, BM_BIT(0));
    const bm_pwr_stop_cfg_t c = {true, false, (uint32_t)BM_WAKE_CAN};
    uint32_t by = 0U;
    TEST_ASSERT_EQUAL(BM_OK, bm_pwr_stop(&c, &by));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)BM_WAKE_CAN, by);
    TEST_ASSERT_EQUAL_UINT32(0U, bm_fake_get(EXTI_IMR) & 1U);
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(0U, BM_PORT_D, BM_EXTI_FALLING, NULL, NULL));
}

/* UT-PWR-06 (BM-PWR-03): a pin source already at its active level when the
 * Stop is armed is reported at once, without WFI, and its line released;
 * this is the edge that came while the core was awake between two Stops. */
static void test_UT_PWR_06_source_already_active(void)
{
    static const struct {
        uint32_t source;
        uint32_t a, d, e; /* GPIOA, GPIOD, GPIOE input levels */
    } cases[] = {
        {(uint32_t)BM_WAKE_ACC, BM_BIT(3), BM_BIT(0), BM_BIT(1)}, /* INT2 high */
        {(uint32_t)BM_WAKE_UART, 0U, BM_BIT(0), 0U},              /* RX low */
        {(uint32_t)BM_WAKE_CAN, BM_BIT(3), 0U, 0U},               /* CAN dominant */
    };
    for (size_t k = 0U; k < sizeof cases / sizeof cases[0]; k++) {
        bm_exti_release(0U);
        bm_test_reset();
        bm_fake_put(GPIOA_IDR, cases[k].a);
        bm_fake_put(GPIOD_IDR, cases[k].d);
        bm_fake_put(GPIOE_IDR2, cases[k].e);
        const uint32_t wfi_before = g_fake_wfi_count;
        const bm_pwr_stop_cfg_t c = {true, false, cases[k].source | (uint32_t)BM_WAKE_RTC};
        uint32_t by = 0U;
        TEST_ASSERT_EQUAL(BM_OK, bm_pwr_stop(&c, &by));
        TEST_ASSERT_EQUAL_UINT32(cases[k].source, by);
        TEST_ASSERT_EQUAL_UINT32(wfi_before, g_fake_wfi_count); /* never slept */
        TEST_ASSERT_EQUAL_UINT32(0U, bm_fake_get(BM_EXTI_BASE) & (BM_BIT(0) | BM_BIT(1) | BM_BIT(3)));
    }
}

static void wfi_rtc_int1(void)
{
    bm_fake_put(EXTI_PR, BM_BIT(22));
    bm_fake_put(GPIOE_IDR2, s_int1_high ? 1U : 0U);
}

/* UT-PWR-07 (BM-PWR-03, BM-ACC-07): after any wake, an owned EXTI line whose
 * latched source is at its active level is served once (software pending
 * flag and NVIC), so an INT1 that rose while the core slept, and will not
 * make another edge, is not left stuck high. */
static void test_UT_PWR_07_replay_latched_source_after_wake(void)
{
    for (int level = 0; level < 2; level++) {
        bm_exti_release(0U);
        bm_test_reset();
        TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(0U, BM_PORT_E, BM_EXTI_RISING, owner_cb, NULL));
        s_owner_calls = 0;
        s_int1_high = level != 0;
        bm_fake_put(GPIOA_IDR, BM_BIT(3));
        bm_fake_put(GPIOD_IDR, BM_BIT(0));
        g_fake_wfi_hook = wfi_rtc_int1;
        const bm_pwr_stop_cfg_t c = {true, false, (uint32_t)BM_WAKE_RTC};
        uint32_t by = 0U;
        TEST_ASSERT_EQUAL(BM_OK, bm_pwr_stop(&c, &by));
        TEST_ASSERT_EQUAL_UINT32((uint32_t)BM_WAKE_RTC, by);
        const long ispr = bm_fake_log_find(0, NVIC_ISPR0, BM_BIT(6), BM_BIT(6));
        bm_fake_put(EXTI_PR, 0U);
        bm_exti_dispatch(1U);
        bm_exti_dispatch(1U);
        if (level != 0) {
            TEST_ASSERT_TRUE(ispr >= 0);
            TEST_ASSERT_EQUAL_INT(1, s_owner_calls);
        } else {
            TEST_ASSERT_TRUE(ispr < 0);
            TEST_ASSERT_EQUAL_INT(0, s_owner_calls);
        }
    }
    bm_exti_release(0U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_RTC_01_calendar);
    RUN_TEST(test_UT_RTC_02_area_header);
    RUN_TEST(test_UT_PWR_01_standby_order);
    RUN_TEST(test_UT_PWR_01_stop_needs_source);
    RUN_TEST(test_UT_PWR_04_stop_arms_pin_wake_sources);
    RUN_TEST(test_UT_PWR_05_can_wake_lends_exti0);
    RUN_TEST(test_UT_PWR_06_source_already_active);
    RUN_TEST(test_UT_PWR_07_replay_latched_source_after_wake);
    RUN_TEST(test_UT_RTC_04_init_lse);
    RUN_TEST(test_UT_RTC_04_init_paths);
    RUN_TEST(test_UT_RTC_05_calendar_registers);
    RUN_TEST(test_UT_RTC_06_wakeup_and_alarm);
    RUN_TEST(test_UT_RTC_07_backup_sram);
    return UNITY_END();
}
