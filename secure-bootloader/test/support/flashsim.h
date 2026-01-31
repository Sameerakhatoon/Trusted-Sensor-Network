/* SPDX-License-Identifier: Apache-2.0 */
/*
 * flashsim: a host model of the STM32F407's 1 MB flash and 528-byte OTP
 * area, used by every host test and by the FI-01 power-cut campaign.
 *
 * What it models (RM0090 s3.6):
 *   - the sector map (4 x 16 KB, 64 KB, 7 x 128 KB) and erase to 0xFF;
 *   - programming only clears bits (new = old AND data);
 *   - OTP bytes that can only be programmed, never erased (s3.8).
 * What it adds for fault injection (SB-FI-02):
 *   - a cut at erase/program operation number N, in one of three modes:
 *       BEFORE  nothing of operation N happens;
 *       TORN    a random subset of the bits that should change do change
 *               (program: 1 to 0; erase: either 0 to 1 per bit, or random
 *               bytes, chosen by the seed);
 *       AFTER   operation N completes;
 *     after the cut the "MCU is off": every later erase or program fails
 *     and changes nothing, until flashsim_power_on().
 * What it does not model: timing, the CPU stall, weak bits that read
 * correctly and flip later (TH-11 residual risk, see docs/fault-injection.md).
 */
#ifndef TSN_FLASHSIM_H
#define TSN_FLASHSIM_H

#include <stdbool.h>
#include <stdint.h>

#include "flash_if.h"
#include "otp_counter.h"

typedef enum { FS_CUT_NONE = 0, FS_CUT_BEFORE, FS_CUT_TORN, FS_CUT_AFTER } fs_cut_mode_t;

void flashsim_reset(void);                 /* all flash 0xFF, OTP 0xFF, counters 0 */
void flashsim_arm_cut(uint32_t op_index, fs_cut_mode_t mode, uint32_t seed);
void flashsim_disarm(void);
void flashsim_power_on(void);              /* contents kept, cut disarmed */
bool flashsim_dead(void);
uint32_t flashsim_ops(void);               /* erase + program operations so far */
void flashsim_clear_ops(void);
uint32_t flashsim_erase_count(uint32_t sector_base);
uint32_t flashsim_overwrites(void);        /* programs that tried to set a 0 bit to 1 */

uint8_t *flashsim_ptr(uint32_t addr);      /* direct view of flash or OTP */
const bs_flash_if_t *flashsim_if(void);
const otp_if_t *flashsim_otp_if(void);

/* Whole-device snapshot for fast restore between FI runs. */
typedef struct flashsim_snap flashsim_snap_t;
flashsim_snap_t *flashsim_snap_new(void);
void flashsim_snap_save(flashsim_snap_t *s);
void flashsim_snap_load(const flashsim_snap_t *s);
void flashsim_snap_free(flashsim_snap_t *s);

/* Operation trace (kind and address of each operation since the last
 * clear), used by FI-01 to label its cut points. */
#define FS_OP_ERASE   1u
#define FS_OP_PROGRAM 2u
#define FS_OP_OTP     3u
#define FS_TRACE_MAX  8192u
void flashsim_trace_get(uint32_t i, uint8_t *kind, uint32_t *addr);

/* Generic flash ops used by the test "application" (slot writes). */
int flashsim_erase(uint32_t sector_base);
int flashsim_program(uint32_t addr, const uint32_t *words, uint32_t n);

#endif /* TSN_FLASHSIM_H */
