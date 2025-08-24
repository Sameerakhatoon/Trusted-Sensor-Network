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

#define BM_SUP_MAX 8

/* Returns a checkpoint id, or -1 when the table is full. */
int bm_sup_register(const char *name);
void bm_sup_checkin(int id);
/* Refresh the IWDG if all checkpoints checked in; returns true if it did. */
bool bm_sup_poll(void);
/* Bit mask of checkpoints that have not checked in (for the breadcrumb). */
uint32_t bm_sup_missing(void);
const char *bm_sup_name(int id);
void bm_sup_reset(void);

#endif /* BM_SUP_H */
