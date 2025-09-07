/* SPDX-License-Identifier: Apache-2.0 */
/* UT-CLK-01, UT-CLK-02: PLL limits, derived clocks, and the init sequence. */
#include "unity.h"

#include "bm_clock.h"
#include "bm_regs.h"
#include "bm_sys.h"
#include "test_support.h"

#define RCC_CR      (BM_RCC_BASE + 0x00U)
#define RCC_PLLCFGR (BM_RCC_BASE + 0x04U)
#define RCC_CFGR    (BM_RCC_BASE + 0x08U)
#define FLASH_ACR   (BM_FLASHIF_BASE + 0x00U)

void setUp(void)
{
    bm_test_reset();
    bm_fake_put(RCC_CR, BM_RCC_CR_HSION | BM_RCC_CR_HSIRDY);
    bm_fake_put(RCC_PLLCFGR, 0x24003010UL);
}

void tearDown(void)
{
}

/* UT-CLK-01: the chosen HSE values, the HSI fallback, and refused values. */
static void test_UT_CLK_01_pll_check(void)
{
    uint32_t sys = 0;
    TEST_ASSERT_EQUAL(BM_OK, bm_clock_pll_check(8000000UL, 4, 168, 2, 7, &sys));
    TEST_ASSERT_EQUAL_UINT32(168000000UL, sys);
    TEST_ASSERT_EQUAL(BM_OK, bm_clock_pll_check(16000000UL, 8, 168, 2, 7, &sys));
    TEST_ASSERT_EQUAL_UINT32(168000000UL, sys);
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_clock_pll_check(8000000UL, 2, 168, 2, 7, &sys));  /* VCO in 4 MHz */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_clock_pll_check(8000000UL, 4, 168, 3, 7, &sys)); /* P odd */
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_clock_pll_check(8000000UL, 4, 168, 2, 6, &sys));  /* 56 MHz */
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_clock_pll_check(8000000UL, 4, 200, 2, 9, &sys));  /* 200 MHz */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_clock_pll_check(8000000UL, 1, 168, 2, 7, &sys));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_clock_pll_check(8000000UL, 4, 433, 2, 7, &sys));
}

static void test_UT_CLK_01_derived(void)
{
    uint32_t hz[BM_CLK_COUNT];
    bm_clock_derive(168000000UL, 1, 4, 2, hz);
    TEST_ASSERT_EQUAL_UINT32(168000000UL, hz[BM_CLK_SYSCLK]);
    TEST_ASSERT_EQUAL_UINT32(168000000UL, hz[BM_CLK_HCLK]);
    TEST_ASSERT_EQUAL_UINT32(42000000UL, hz[BM_CLK_PCLK1]);
    TEST_ASSERT_EQUAL_UINT32(84000000UL, hz[BM_CLK_PCLK2]);
    TEST_ASSERT_EQUAL_UINT32(84000000UL, hz[BM_CLK_TIMCLK1]);
    TEST_ASSERT_EQUAL_UINT32(168000000UL, hz[BM_CLK_TIMCLK2]);
    bm_clock_derive(16000000UL, 1, 1, 1, hz);
    TEST_ASSERT_EQUAL_UINT32(16000000UL, hz[BM_CLK_TIMCLK1]);
}

/* UT-CLK-02: the healthy sequence: latency 5 before SW = PLL, CSS on. */
static void test_UT_CLK_02_sequence_hse(void)
{
    TEST_ASSERT_EQUAL(BM_CLK_OK, bm_clock_init());
    const uint32_t pll = bm_fake_get(RCC_PLLCFGR);
    TEST_ASSERT_EQUAL_UINT32(4, pll & 0x3F);
    TEST_ASSERT_EQUAL_UINT32(168, (pll >> 6) & 0x1FF);
    TEST_ASSERT_EQUAL_UINT32(0, (pll >> 16) & 3);
    TEST_ASSERT_EQUAL_UINT32(7, (pll >> 24) & 0xF);
    TEST_ASSERT_TRUE((pll & BM_RCC_PLLCFGR_PLLSRC_HSE) != 0);
    TEST_ASSERT_TRUE((pll & (1UL << 29)) != 0); /* reserved bit kept */

    const long lat = bm_fake_log_find(0, FLASH_ACR, 7U, 5U);
    const long sw = bm_fake_log_find(0, RCC_CFGR, BM_RCC_CFGR_SW_Msk, BM_RCC_CFGR_SW_PLL);
    TEST_ASSERT_TRUE(lat >= 0);
    TEST_ASSERT_TRUE(sw >= 0);
    TEST_ASSERT_TRUE(lat < sw);
    /* Prescalers set before the switch. */
    const long pre = bm_fake_log_find(0, RCC_CFGR, BM_RCC_CFGR_PPRE1_Msk, 5UL << BM_RCC_CFGR_PPRE1_Pos);
    TEST_ASSERT_TRUE(pre >= 0 && pre <= sw);
    TEST_ASSERT_TRUE((bm_fake_get(RCC_CR) & BM_RCC_CR_CSSON) != 0);
    TEST_ASSERT_TRUE((bm_fake_get(FLASH_ACR) & (BM_FLASH_ACR_ICEN | BM_FLASH_ACR_DCEN | BM_FLASH_ACR_PRFTEN)) ==
                     (BM_FLASH_ACR_ICEN | BM_FLASH_ACR_DCEN | BM_FLASH_ACR_PRFTEN));
    TEST_ASSERT_EQUAL_UINT32(42000000UL, bm_clock_hz(BM_CLK_PCLK1));
    TEST_ASSERT_EQUAL_UINT32(168000000UL, g_bm_hclk_hz);
}

/* UT-CLK-02: HSE never ready: bounded wait, HSI with M = 8, degraded. */
static void test_UT_CLK_02_hse_timeout(void)
{
    g_test_hw.hse_dead = true;
    TEST_ASSERT_EQUAL(BM_CLK_DEGRADED_HSI, bm_clock_init());
    const uint32_t pll = bm_fake_get(RCC_PLLCFGR);
    TEST_ASSERT_EQUAL_UINT32(8, pll & 0x3F);
    TEST_ASSERT_TRUE((pll & BM_RCC_PLLCFGR_PLLSRC_HSE) == 0);
    TEST_ASSERT_TRUE((bm_fake_get(RCC_CR) & (BM_RCC_CR_HSEON | BM_RCC_CR_CSSON)) == 0);
    TEST_ASSERT_EQUAL_UINT32(168000000UL, bm_clock_hz(BM_CLK_SYSCLK));
}

/* UT-CLK-02: PLL never locks: stays on HSI 16 MHz, reports the failure. */
static void test_UT_CLK_02_pll_dead(void)
{
    g_test_hw.pll_dead = true;
    TEST_ASSERT_EQUAL(BM_CLK_FAILED_HSI16, bm_clock_init());
    TEST_ASSERT_EQUAL_UINT32(16000000UL, bm_clock_hz(BM_CLK_SYSCLK));
    TEST_ASSERT_EQUAL_UINT32(0, bm_fake_get(RCC_CFGR) & BM_RCC_CFGR_SW_Msk);
}

/* CSS NMI: handled, back on PLL from HSI, event counted. */
static void test_UT_CLK_02_css_nmi(void)
{
    TEST_ASSERT_EQUAL(BM_CLK_OK, bm_clock_init());
    TEST_ASSERT_EQUAL_UINT32(0, bm_nmi_hook()); /* not a CSS NMI */
    bm_fake_put(BM_RCC_BASE + 0x0CU, BM_RCC_CIR_CSSF);
    TEST_ASSERT_EQUAL_UINT32(1, bm_nmi_hook());
    TEST_ASSERT_EQUAL(BM_CLK_DEGRADED_HSI, bm_clock_status());
    TEST_ASSERT_EQUAL_UINT32(1, bm_clock_css_events());
    TEST_ASSERT_EQUAL_UINT32(8, bm_fake_get(RCC_PLLCFGR) & 0x3F);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_CLK_01_pll_check);
    RUN_TEST(test_UT_CLK_01_derived);
    RUN_TEST(test_UT_CLK_02_sequence_hse);
    RUN_TEST(test_UT_CLK_02_hse_timeout);
    RUN_TEST(test_UT_CLK_02_pll_dead);
    RUN_TEST(test_UT_CLK_02_css_nmi);
    return UNITY_END();
}
