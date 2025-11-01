/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Clock tree: 168 MHz SYSCLK from the 8 MHz HSE through the main PLL with a
 * 2 MHz VCO input (ADR-009), flash wait states and the ART accelerator, the
 * HSI fallback and the clock security system (section 6.4).
 *
 *   HSE 8 MHz /M=4 -> 2 MHz x N=168 -> VCO 336 MHz
 *     /P=2 -> SYSCLK 168 MHz -> AHB /1 = HCLK 168 MHz
 *                               APB1 /4 = PCLK1 42 MHz (timers x2 = 84 MHz)
 *                               APB2 /2 = PCLK2 84 MHz (timers x2 = 168 MHz)
 *     /Q=7 -> 48 MHz (USB, SDIO, RNG)
 */
#ifndef BM_CLOCK_H
#define BM_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"

typedef enum {
    BM_CLK_OK = 0,           /* HSE and PLL, 168 MHz */
    BM_CLK_DEGRADED_HSI = 1, /* HSE failed: HSI and PLL, still 168 MHz */
    BM_CLK_FAILED_HSI16 = 2, /* PLL or flash latency failed: HSI 16 MHz */
} bm_clk_status_t;

typedef enum {
    BM_CLK_SYSCLK = 0,
    BM_CLK_HCLK,
    BM_CLK_PCLK1,
    BM_CLK_PCLK2,
    BM_CLK_TIMCLK1,
    BM_CLK_TIMCLK2,
    BM_CLK_COUNT
} bm_clk_id_t;

/* PLL settings for the two sources (ADR-009, BM-CLK-01, BM-CLK-04). */
#define BM_HSE_HZ               8000000UL
#define BM_HSI_HZ               16000000UL
#define BM_PLL_HSE_M            4U
#define BM_PLL_HSI_M            8U
#define BM_PLL_N                168U
#define BM_PLL_P                2U
#define BM_PLL_Q                7U
#define BM_SYSCLK_HZ            168000000UL
#define BM_FLASH_LATENCY_168MHZ 5U

/* Bounded waits (BM-CLK-04). HSE start-up is about 2 ms typical (DS8626 HSE
 * oscillator characteristics); the bound allows ten times that. */
#define BM_CLK_HSE_TIMEOUT_US    20000UL
#define BM_CLK_PLL_TIMEOUT_US    2000UL
#define BM_CLK_SWITCH_TIMEOUT_US 1000UL

bm_clk_status_t bm_clock_init(void);
bm_clk_status_t bm_clock_status(void);
uint32_t bm_clock_hz(bm_clk_id_t id);
bm_err_t bm_clock_restore_after_stop(void) BM_MUST_CHECK;
void bm_clock_mco1_hse_div5(bool enable);
/* Number of clock security system events handled since boot. */
uint32_t bm_clock_css_events(void);

/* Pure helper (host tested, UT-CLK-01): validates M, N, P and Q against the
 * RM0090 RCC_PLLCFGR limits and returns the SYSCLK it would produce. */
bm_err_t bm_clock_pll_check(uint32_t src_hz, uint32_t m, uint32_t n, uint32_t p, uint32_t q, uint32_t *sysclk_hz);

/* Pure helper: derived bus and timer clocks from SYSCLK and the prescaler
 * divisors (1, 2, 4, 8, 16 for APB). Timer clocks are twice the APB clock
 * when its prescaler is not 1 (BM-CLK-06). */
void bm_clock_derive(uint32_t sysclk_hz, uint32_t ahb_div, uint32_t apb1_div, uint32_t apb2_div,
                     uint32_t out[BM_CLK_COUNT]);

/* NMI hook for the clock security system, called from NMI_Handler. */
uint32_t bm_nmi_hook(void);

#endif /* BM_CLOCK_H */
