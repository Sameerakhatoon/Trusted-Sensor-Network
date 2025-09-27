/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Independent and window watchdogs (section 6.20, RM0090 IWDG and WWDG).
 *
 * IWDG: clocked by the LSI, 17 to 47 kHz on the F407 (DS8626 Table 35), so a
 * timeout computed from the nominal 32 kHz is anywhere from 0.68x to 1.88x the
 * request. The driver uses the measured LSI frequency when given one
 * (bm_lsi_measure, BM-WDG-02). Once started it cannot be stopped.
 *
 * Before Stop mode, PVU and RVU must read 0: ES0182 2.8.1 and 2.8.2 say they
 * are not reset if Stop is entered right after a PR or RLR write
 * (bm_iwdg_wait_idle, BM-WDG-03).
 *
 * WWDG: tick = 4096 x 2^WDGTB / PCLK1. WDGTB = 3 at 42 MHz is 780 us, and the
 * counter falls from 0x7F to 0x3F (reset) in 64 ticks, about 49.9 ms. The
 * early wake-up interrupt fires at 0x40, one tick before the reset; its
 * handler (priority 2) records the interrupted PC (BM-WDG-06).
 */
#ifndef BM_WDG_H
#define BM_WDG_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_LSI_NOMINAL_HZ 32000UL

typedef struct {
    uint8_t pr;   /* prescaler code 0 to 6: /4 ... /256 */
    uint16_t rlr; /* 0 to 0xFFF */
} bm_iwdg_cfg_t;

/* Pure (UT-WDG-01): PR and RLR for timeout_ms at lsi_hz; the smallest
 * prescaler whose reload fits gives the best resolution. */
bm_err_t bm_iwdg_calc(uint32_t timeout_ms, uint32_t lsi_hz, bm_iwdg_cfg_t *out);
/* Pure: the timeout in microseconds that a configuration gives at lsi_hz. */
uint32_t bm_iwdg_timeout_us(const bm_iwdg_cfg_t *cfg, uint32_t lsi_hz);
/* Pure (UT-WDG-01): one WWDG tick in nanoseconds for WDGTB at pclk1_hz. */
uint32_t bm_wwdg_tick_ns(uint32_t pclk1_hz, uint8_t wdgtb);

/* Use a measured LSI frequency for later timeout calculations. */
void bm_iwdg_set_lsi_hz(uint32_t lsi_hz);
bm_err_t bm_iwdg_start(uint32_t timeout_ms) BM_MUST_CHECK;
/* New timeout for a running IWDG: PR and RLR, then a refresh that loads
 * them. Unlike bm_iwdg_start it does not wait for PVU and RVU, so call
 * bm_iwdg_wait_idle() before Stop (BM-WDG-03, HIL-WDG-03). BM_ERR_BUSY when
 * an earlier update is still in progress (the write would be lost). */
bm_err_t bm_iwdg_reload(uint32_t timeout_ms) BM_MUST_CHECK;
void bm_iwdg_refresh(void);
/* True if the IWDG was already running (option byte WDG_SW = 0). */
bool bm_iwdg_hw_started(void);
/* Wait until PVU and RVU read 0, bounded (BM-WDG-03). */
bm_err_t bm_iwdg_wait_idle(void) BM_MUST_CHECK;

bm_err_t bm_wwdg_start(uint8_t window, bool early_irq) BM_MUST_CHECK;
/* Refresh: only inside the window, or the device resets (intended). */
void bm_wwdg_refresh(void);
uint8_t bm_wwdg_counter(void);

/* Debug builds freeze both watchdogs while the core is halted
 * (DBGMCU_APB1_FZ, BM-WDG-04); release builds do not. */
void bm_wdg_debug_freeze(bool freeze);

/* WWDG early-wake hook: the default writes a WDG_EARLY crash record; the
 * handler passes the stacked frame of the interrupted code. */
void bm_wwdg_early_hook(const uint32_t *frame, uint32_t exc_return);

#endif /* BM_WDG_H */
