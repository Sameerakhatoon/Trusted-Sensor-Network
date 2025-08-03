/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Clock tree bring-up, following the sequence in section 6.4 and the RM0090
 * RCC chapter. Every wait is bounded (BM-CLK-04).
 */
#include "bm_clock.h"

#include <stddef.h>

#include "bm_cpu.h"
#include "bm_regs.h"
#include "bm_sys.h"

static uint32_t s_hz[BM_CLK_COUNT] = {BM_HSI_HZ, BM_HSI_HZ, BM_HSI_HZ, BM_HSI_HZ, BM_HSI_HZ, BM_HSI_HZ};
static bm_clk_status_t s_status = BM_CLK_FAILED_HSI16;
static bool s_use_hse;
static volatile uint32_t s_css_events;

/* RM0090 RCC_PLLCFGR limits. The VCO input must be 1 to 2 MHz (2 MHz
 * recommended to limit jitter), the VCO output 100 to 432 MHz, N 50 to 432,
 * P one of 2, 4, 6, 8, Q 2 to 15, and the 48 MHz domain at most 48 MHz.
 * SYSCLK is at most 168 MHz on the F407 (DS8626). */
bm_err_t bm_clock_pll_check(uint32_t src_hz, uint32_t m, uint32_t n, uint32_t p, uint32_t q,
                            uint32_t *sysclk_hz)
{
    if ((m < 2U) || (m > 63U) || (n < 50U) || (n > 432U) || (q < 2U) || (q > 15U)) {
        return BM_ERR_BADARG;
    }
    if ((p != 2U) && (p != 4U) && (p != 6U) && (p != 8U)) {
        return BM_ERR_BADARG;
    }
    if ((src_hz % m) != 0U) {
        return BM_ERR_BADARG;
    }
    const uint32_t vco_in = src_hz / m;
    if ((vco_in < 1000000UL) || (vco_in > 2000000UL)) {
        return BM_ERR_RANGE;
    }
    const uint64_t vco_out = (uint64_t)vco_in * n;
    if ((vco_out < 100000000ULL) || (vco_out > 432000000ULL)) {
        return BM_ERR_RANGE;
    }
    const uint32_t sysclk = (uint32_t)(vco_out / p);
    const uint32_t clk48 = (uint32_t)(vco_out / q);
    if ((sysclk > BM_SYSCLK_HZ) || (clk48 > 48000000UL)) {
        return BM_ERR_RANGE;
    }
    if (sysclk_hz != NULL) {
        *sysclk_hz = sysclk;
    }
    return BM_OK;
}

void bm_clock_derive(uint32_t sysclk_hz, uint32_t ahb_div, uint32_t apb1_div, uint32_t apb2_div,
                     uint32_t out[BM_CLK_COUNT])
{
    const uint32_t hclk = sysclk_hz / ahb_div;
    out[BM_CLK_SYSCLK] = sysclk_hz;
    out[BM_CLK_HCLK] = hclk;
    out[BM_CLK_PCLK1] = hclk / apb1_div;
    out[BM_CLK_PCLK2] = hclk / apb2_div;
    /* RM0090 clock tree: if the APB prescaler is 1 the timers run at the APB
     * clock, otherwise at twice the APB clock. */
    out[BM_CLK_TIMCLK1] = (apb1_div == 1U) ? out[BM_CLK_PCLK1] : 2U * out[BM_CLK_PCLK1];
    out[BM_CLK_TIMCLK2] = (apb2_div == 1U) ? out[BM_CLK_PCLK2] : 2U * out[BM_CLK_PCLK2];
}

/* PLLM, PLLN, PLLP, PLLSRC and PLLQ. Reserved bits (bit 29 resets to 1)
 * keep their reset value, as RM0090 requires for reserved fields. */
#define PLLCFGR_FIELDS 0x0F437FFFUL

static uint32_t pllcfgr_value(bool hse)
{
    const uint32_t m = hse ? BM_PLL_HSE_M : BM_PLL_HSI_M;
    return BM_FIELD(m, BM_RCC_PLLCFGR_PLLM_Pos) | BM_FIELD(BM_PLL_N, BM_RCC_PLLCFGR_PLLN_Pos) |
           BM_FIELD((BM_PLL_P / 2U) - 1U, BM_RCC_PLLCFGR_PLLP_Pos) |
           BM_FIELD(BM_PLL_Q, BM_RCC_PLLCFGR_PLLQ_Pos) | (hse ? BM_RCC_PLLCFGR_PLLSRC_HSE : 0U);
}

static bm_err_t switch_sysclk(uint32_t sw)
{
    BM_MOD(BM_RCC->CFGR, BM_RCC_CFGR_SW_Msk, BM_FIELD(sw, BM_RCC_CFGR_SW_Pos));
    return bm_wait_reg(&BM_RCC->CFGR, BM_RCC_CFGR_SWS_Msk, BM_FIELD(sw, BM_RCC_CFGR_SWS_Pos),
                       BM_CLK_SWITCH_TIMEOUT_US);
}

/* Flash: disable the caches, pulse their resets, set the latency, enable
 * prefetch and both caches, and read back the latency (BM-CLK-02, BM-CLK-03).
 * Wait states are raised before the frequency is raised. */
static bm_err_t flash_set_latency(uint32_t ws)
{
    BM_CLR(BM_FLASHIF->ACR, BM_FLASH_ACR_ICEN | BM_FLASH_ACR_DCEN | BM_FLASH_ACR_PRFTEN);
    BM_SET(BM_FLASHIF->ACR, BM_FLASH_ACR_ICRST | BM_FLASH_ACR_DCRST);
    BM_CLR(BM_FLASHIF->ACR, BM_FLASH_ACR_ICRST | BM_FLASH_ACR_DCRST);
    BM_MOD(BM_FLASHIF->ACR, BM_FLASH_ACR_LATENCY_Msk, ws);
    BM_SET(BM_FLASHIF->ACR, BM_FLASH_ACR_PRFTEN | BM_FLASH_ACR_ICEN | BM_FLASH_ACR_DCEN);
    if ((BM_RD(BM_FLASHIF->ACR) & BM_FLASH_ACR_LATENCY_Msk) != ws) {
        return BM_ERR_HW;
    }
    return BM_OK;
}

static void update_table(uint32_t sysclk)
{
    bm_clock_derive(sysclk, 1U, 4U, 2U, s_hz);
    g_bm_hclk_hz = s_hz[BM_CLK_HCLK];
}

/* Start the PLL from the chosen source and switch SYSCLK to it. Assumes the
 * PLL is off and SYSCLK is not the PLL. */
static bm_err_t pll_start(bool hse)
{
    BM_MOD(BM_RCC->PLLCFGR, PLLCFGR_FIELDS, pllcfgr_value(hse));
    BM_SET(BM_RCC->CR, BM_RCC_CR_PLLON);
    bm_err_t err = bm_wait_reg(&BM_RCC->CR, BM_RCC_CR_PLLRDY, BM_RCC_CR_PLLRDY, BM_CLK_PLL_TIMEOUT_US);
    if (err != BM_OK) {
        return err;
    }
    err = flash_set_latency(BM_FLASH_LATENCY_168MHZ);
    if (err != BM_OK) {
        return err;
    }
    /* AHB /1, APB1 /4 (101), APB2 /2 (100), before the switch. */
    BM_MOD(BM_RCC->CFGR, BM_RCC_CFGR_HPRE_Msk | BM_RCC_CFGR_PPRE1_Msk | BM_RCC_CFGR_PPRE2_Msk,
           BM_FIELD(5U, BM_RCC_CFGR_PPRE1_Pos) | BM_FIELD(4U, BM_RCC_CFGR_PPRE2_Pos));
    return switch_sysclk(BM_RCC_CFGR_SW_PLL);
}

static void fall_back_to_hsi16(void)
{
    (void)switch_sysclk(BM_RCC_CFGR_SW_HSI);
    BM_CLR(BM_RCC->CR, BM_RCC_CR_PLLON);
    BM_CLR(BM_RCC->CFGR, BM_RCC_CFGR_HPRE_Msk | BM_RCC_CFGR_PPRE1_Msk | BM_RCC_CFGR_PPRE2_Msk);
    bm_clock_derive(BM_HSI_HZ, 1U, 1U, 1U, s_hz);
    g_bm_hclk_hz = BM_HSI_HZ;
}

bm_clk_status_t bm_clock_init(void)
{
    bm_dwt_init();

    /* Make sure HSI is on and selected, so the routine is safe to re-run. */
    BM_SET(BM_RCC->CR, BM_RCC_CR_HSION);
    bm_ignore(bm_wait_reg(&BM_RCC->CR, BM_RCC_CR_HSIRDY, BM_RCC_CR_HSIRDY, BM_CLK_SWITCH_TIMEOUT_US));
    if ((BM_RD(BM_RCC->CFGR) & BM_RCC_CFGR_SWS_Msk) != 0U) {
        (void)switch_sysclk(BM_RCC_CFGR_SW_HSI);
    }
    BM_CLR(BM_RCC->CR, BM_RCC_CR_PLLON | BM_RCC_CR_CSSON);
    bm_ignore(bm_wait_reg(&BM_RCC->CR, BM_RCC_CR_PLLRDY, 0U, BM_CLK_PLL_TIMEOUT_US));

    /* 1. HSE on, bounded wait. */
    BM_SET(BM_RCC->CR, BM_RCC_CR_HSEON);
    s_use_hse = (bm_wait_reg(&BM_RCC->CR, BM_RCC_CR_HSERDY, BM_RCC_CR_HSERDY, BM_CLK_HSE_TIMEOUT_US) == BM_OK);
    if (!s_use_hse) {
        BM_CLR(BM_RCC->CR, BM_RCC_CR_HSEON);
    }

    /* 2, 3. PWR clock (with the errata read-back) and voltage scale 1. */
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_PWREN);
    BM_SET(BM_PWR->CR, BM_PWR_CR_VOS);

    /* 4 to 8. PLL, flash latency and caches, prescalers, switch. */
    if (pll_start(s_use_hse) != BM_OK) {
        fall_back_to_hsi16();
        s_status = BM_CLK_FAILED_HSI16;
        return s_status;
    }

    /* 9. Clock security system watches the HSE (BM-CLK-05). */
    if (s_use_hse) {
        BM_SET(BM_RCC->CR, BM_RCC_CR_CSSON);
    }

    /* 10. Frequency table; SysTick is programmed by the time service. */
    update_table(BM_SYSCLK_HZ);
    s_status = s_use_hse ? BM_CLK_OK : BM_CLK_DEGRADED_HSI;
    return s_status;
}

void bm_clock_early_init(void)
{
    (void)bm_clock_init();
}

bm_clk_status_t bm_clock_status(void)
{
    return s_status;
}

uint32_t bm_clock_hz(bm_clk_id_t id)
{
    return ((uint32_t)id < (uint32_t)BM_CLK_COUNT) ? s_hz[id] : 0U;
}

uint32_t bm_clock_css_events(void)
{
    return s_css_events;
}

/* The system wakes from Stop on HSI (RM0090 PWR chapter, exiting Stop mode):
 * restart the HSE if it was in use, then the PLL, and switch back. The PLL
 * configuration register keeps its value through Stop. */
bm_err_t bm_clock_restore_after_stop(void)
{
    if (s_status == BM_CLK_FAILED_HSI16) {
        return BM_OK;
    }
    if (s_use_hse) {
        BM_SET(BM_RCC->CR, BM_RCC_CR_HSEON);
        if (bm_wait_reg(&BM_RCC->CR, BM_RCC_CR_HSERDY, BM_RCC_CR_HSERDY, BM_CLK_HSE_TIMEOUT_US) != BM_OK) {
            BM_CLR(BM_RCC->CR, BM_RCC_CR_HSEON);
            s_use_hse = false;
            s_status = BM_CLK_DEGRADED_HSI;
            BM_MOD(BM_RCC->PLLCFGR, PLLCFGR_FIELDS, pllcfgr_value(false));
        }
    }
    BM_SET(BM_RCC->CR, BM_RCC_CR_PLLON);
    bm_err_t err = bm_wait_reg(&BM_RCC->CR, BM_RCC_CR_PLLRDY, BM_RCC_CR_PLLRDY, BM_CLK_PLL_TIMEOUT_US);
    if (err == BM_OK) {
        err = switch_sysclk(BM_RCC_CFGR_SW_PLL);
    }
    if (err != BM_OK) {
        fall_back_to_hsi16();
        s_status = BM_CLK_FAILED_HSI16;
        return err;
    }
    if (s_use_hse) {
        BM_SET(BM_RCC->CR, BM_RCC_CR_CSSON);
    }
    update_table(BM_SYSCLK_HZ);
    return BM_OK;
}

void bm_clock_mco1_hse_div5(bool enable)
{
    /* MCO1 = HSE (10), prescaler /5 (111): 1.6 MHz on PA8 (BM-CLK-08). The pin
     * itself (PA8, AF0) is configured by the board layer. */
    if (enable) {
        BM_MOD(BM_RCC->CFGR, BM_RCC_CFGR_MCO1_Msk | BM_RCC_CFGR_MCO1PRE_Msk,
               BM_FIELD(2U, BM_RCC_CFGR_MCO1_Pos) | BM_FIELD(7U, BM_RCC_CFGR_MCO1PRE_Pos));
    } else {
        BM_CLR(BM_RCC->CFGR, BM_RCC_CFGR_MCO1_Msk | BM_RCC_CFGR_MCO1PRE_Msk);
    }
}

/* Clock security system: the HSE stopped. Hardware has already switched
 * SYSCLK to HSI and stopped the PLL (RM0090 clock security system). Clear
 * CSSF, restart the PLL from HSI and continue at 168 MHz (BM-CLK-05). */
uint32_t bm_nmi_hook(void)
{
    if ((BM_RD(BM_RCC->CIR) & BM_RCC_CIR_CSSF) == 0U) {
        return 0U;
    }
    BM_SET(BM_RCC->CIR, BM_RCC_CIR_CSSC);
    s_css_events++;
    s_use_hse = false;
    BM_CLR(BM_RCC->CR, BM_RCC_CR_HSEON | BM_RCC_CR_CSSON);
    if ((BM_RD(BM_RCC->CFGR) & BM_RCC_CFGR_SWS_Msk) != 0U) {
        (void)switch_sysclk(BM_RCC_CFGR_SW_HSI);
    }
    BM_CLR(BM_RCC->CR, BM_RCC_CR_PLLON);
    if ((bm_wait_reg(&BM_RCC->CR, BM_RCC_CR_PLLRDY, 0U, BM_CLK_PLL_TIMEOUT_US) != BM_OK) ||
        (pll_start(false) != BM_OK)) {
        fall_back_to_hsi16();
        s_status = BM_CLK_FAILED_HSI16;
        return 1U;
    }
    update_table(BM_SYSCLK_HZ);
    s_status = BM_CLK_DEGRADED_HSI;
    return 1U;
}
