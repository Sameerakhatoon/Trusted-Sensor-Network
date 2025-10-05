/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Watchdog supervision (BM-WDG-07): the IWDG is refreshed only when every
 * registered checkpoint has checked in since the last refresh. Repo 3 maps
 * checkpoints to tasks. Never refresh a watchdog from an interrupt that can
 * keep firing while the main code is dead (section 6.20 strategy).
 */
#ifndef BM_SUP_H
#define BM_SUP_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_SUP_MAX 8

/* Returns a checkpoint id, or -1 when the table is full. */
int bm_sup_register(const char *name);
void bm_sup_checkin(int id);
/* Refresh the IWDG if all checkpoints checked in; returns true if it did.
 * A refused refresh records the breadcrumb below. */
bool bm_sup_poll(void);
/* Bit mask of checkpoints that have not checked in (for the breadcrumb). */
uint32_t bm_sup_missing(void);
/* The breadcrumb of the last refused refresh, kept in BKP8R across resets
 * (FI-WDG-01): the registered checkpoints and those that had checked in, one
 * bit per checkpoint id. Both 0 when no refresh was ever refused. */
void bm_sup_breadcrumb(uint32_t *registered, uint32_t *checked_in);
const char *bm_sup_name(int id);
void bm_sup_reset(void);

/* LSI calibration (BM-WDG-02, BM-RTC-02): measure the LSI with TIM5
 * (bm_lsi_measure, BM-TIM-05) and give the result to the IWDG reload and
 * the RTC prescaler maths. Call at boot before bm_rtc_init() and
 * bm_iwdg_start(). A measurement outside the DS8626 LSI range (17 to
 * 47 kHz) is refused with BM_ERR_RANGE and both drivers keep the nominal
 * 32 kHz. An RTC already running from an earlier boot keeps the prescaler
 * that boot's calibration set. *lsi_hz (may be NULL) gets the measured value,
 * or 0 when the measurement failed. */
#define BM_SUP_LSI_MIN_HZ 17000UL
#define BM_SUP_LSI_MAX_HZ 47000UL
bm_err_t bm_sup_lsi_calibrate(uint32_t *lsi_hz);

/* PVD supervision (BM-RST-03): enable the PVD at BM_PWR_PLS_FW on EXTI 16.
 * When the supply falls below it the handler sets a flag, flushes the log
 * ring and inhibits new flash operations; the main loop reports it through
 * bm_sup_pvd_seen() and logs it. The inhibit stays until the next reset
 * (the brown-out reset follows if the supply keeps falling). */
bm_err_t bm_sup_pvd_enable(void);
bool bm_sup_pvd_seen(void);

#endif /* BM_SUP_H */
