/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Clock tree for the bootloader (ADR-13): HSE 8 MHz -> PLL 168 MHz, AHB 168,
 * APB1 42 (/4), APB2 84 (/2), 5 flash wait states with the ART accelerator
 * and prefetch on (RM0090 s3.5.1 table 10 at 2.7 to 3.6 V; s6.3.2 PLL:
 * VCO in 1 to 2 MHz, so M = 4 for HSE and M = 8 for HSI; N = 168; P = 2;
 * Q = 7 for 48 MHz). If HSE does not start, the same PLL runs from HSI.
 *
 * This replaces repo 1's bm_clock in the bootloader image only: it is the
 * same tree in about a tenth of the size and without 64-bit division.
 * repo 1's Reset_Handler calls bm_clock_early_init() (weak there).
 */
#include "bm_regs.h"
#include "hal.h"

#define RCC_PLLCFGR_SRC_HSE (1u << 22)
#define FLASH_ACR_5WS_ART   ((1u << 8) | (1u << 9) | (1u << 10) | 5u) /* PRFTEN ICEN DCEN */
#define HSE_TIMEOUT         50000u

uint32_t g_hal_hclk = 16000000u;

void bm_clock_early_init(void);
void bm_clock_early_init(void)
{
    uint32_t src = RCC_PLLCFGR_SRC_HSE;
    uint32_t m = 4u;
    BM_SET(BM_RCC->CR, BM_RCC_CR_HSEON);
    uint32_t i = 0u;
    while (((BM_RD(BM_RCC->CR) & BM_RCC_CR_HSERDY) == 0u) && (i < HSE_TIMEOUT)) {
        i++;
    }
    if (i >= HSE_TIMEOUT) {
        BM_CLR(BM_RCC->CR, BM_RCC_CR_HSEON); /* degraded: PLL from HSI */
        src = 0u;
        m = 8u;
    }
    BM_WR(BM_RCC->PLLCFGR, src | (7u << 24) | (0u << 16) | (168u << 6) | m);
    BM_SET(BM_RCC->CR, BM_RCC_CR_PLLON);
    while ((BM_RD(BM_RCC->CR) & BM_RCC_CR_PLLRDY) == 0u) {
    }
    BM_WR(BM_FLASHIF->ACR, FLASH_ACR_5WS_ART); /* wait states before the speed-up */
    while ((BM_RD(BM_FLASHIF->ACR) & 7u) != 5u) {
    }
    /* HPRE /1, PPRE1 /4 (101 at bits 12:10), PPRE2 /2 (100 at bits 15:13), SW = PLL */
    BM_WR(BM_RCC->CFGR, (5u << 10) | (4u << 13) | 2u);
    while ((BM_RD(BM_RCC->CFGR) & (3u << 2)) != (2u << 2)) {
    }
    g_hal_hclk = 168000000u;
}
