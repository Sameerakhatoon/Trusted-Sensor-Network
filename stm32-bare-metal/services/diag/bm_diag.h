/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Diagnostics: fault capture, crash records, the crash ring in flash, reset
 * cause and counters (sections 6.21, 6.25, 6.26).
 *
 * Fault path: fault_entry.S -> bm_fault_c() writes a sealed
 * bm_crash_record_v1 into backup SRAM (0x40024100), prints a one-line
 * summary with polled UART output, stops at BKPT only when a debugger is
 * attached, then resets. Next boot: bm_diag_init() validates that record,
 * copies it into the next free 1 KB slot of the crash ring in flash sector 4
 * from normal context, marks it consumed and counts it (ADR-005).
 */
#ifndef BM_DIAG_H
#define BM_DIAG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_crash.h"
#include "bm_err.h"

typedef enum {
    BM_RESET_UNKNOWN = 0,
    BM_RESET_POR = 1,
    BM_RESET_BOR = 2,
    BM_RESET_IWDG = 3,
    BM_RESET_WWDG = 4,
    BM_RESET_LOWPOWER = 5,
    BM_RESET_SOFTWARE = 6,
    BM_RESET_PIN = 7,
    BM_RESET_STANDBY_WAKE = 8,
} bm_reset_cause_t;

/* Pure (UT-RST-01): resolve one primary cause from RCC_CSR flags in the
 * documented priority order: POR, BOR, IWDG, WWDG, low-power, software, pin.
 * PINRSTF accompanies almost every reset, because the internal reset drives
 * the NRST pin, so it counts only when nothing else is set. A Standby wake
 * (PWR_CSR SBF) is reported before everything except POR. */
bm_reset_cause_t bm_reset_resolve(uint32_t csr, bool standby_flag);
const char *bm_reset_cause_name(bm_reset_cause_t c);

typedef struct {
    bm_reset_cause_t cause;
    uint32_t raw_csr;
    uint32_t sw_reason; /* BKP4R reason when cause is SOFTWARE */
    uint32_t boot_count;
    uint32_t crash_count;
    uint16_t iwdg_resets;
    uint16_t wwdg_resets;
    bool safe_mode;     /* three assert resets within 60 s (G5) */
    bool crash_pending; /* a valid record was found at boot */
} bm_diag_boot_t;

/* Run once early in main: reset cause (then RMVF), counters, crash record
 * copy to flash, safe-mode decision. */
bm_err_t bm_diag_init(void);
const bm_diag_boot_t *bm_diag_boot(void);
bool bm_diag_safe_mode(void);

/* The live backup SRAM crash record (may be consumed or empty). */
bm_crash_record_v1 *bm_diag_bkp_record(void);
/* Read slot n of the flash crash ring (newest first is n = 0). */
bm_err_t bm_diag_ring_read(uint32_t n, bm_crash_record_v1 *out) BM_MUST_CHECK;
uint32_t bm_diag_ring_count(void);
/* Erase the ring sector (normal context only). */
bm_err_t bm_diag_ring_clear(void) BM_MUST_CHECK;

/* The 20-byte GNU build ID of the running image. */
const uint8_t *bm_diag_build_id(void);

/* Enable the configurable fault traps: DIV_0_TRP always, UNALIGN_TRP and
 * DISDEFWBUF in debug builds (BM-FLT-10, BM-FLT-11). */
void bm_diag_enable_traps(bool debug);

/* Write a record from normal context (WWDG early warning uses this with
 * the stacked PC of the interrupted code). */
void bm_diag_record_now(bm_crash_reason_t reason, const uint32_t *frame, uint32_t exc_return);

/* Fault hook for an RTOS (repo 3, FW-FLT-01). Called after the crash
 * record has been built in backup SRAM and before the reset, on:
 *   - the fault path (HardFault, MemManage, BusFault, UsageFault, NMI and
 *     unhandled vectors), before the summary line and the reset;
 *   - a failed BM_ASSERT, before the summary line and the reset;
 *   - the WWDG early wake-up, before the handler returns and the watchdog
 *     resets the device.
 * The hook may add context, for example the running task's name in
 * rec->context; the record is resealed afterwards. frame is the stacked
 * exception frame, NULL when it failed validation, and always NULL for an
 * assert (rec->assert_pc, assert_lr and assert_line say where it fired).
 * exc_number is ICSR.VECTACTIVE: 0 thread mode, 3 HardFault, 4 MemManage,
 * 5 BusFault, 6 UsageFault, 16 + n for IRQ n (16 for the WWDG early
 * wake-up). On a fault the hook runs on the 512-byte emergency stack; on
 * an assert or the WWDG, on the interrupted stack. Keep it short, touch
 * only RAM, and never block or call the RTOS scheduler. With no hook set
 * the bare-metal behaviour is unchanged. */
typedef void (*bm_fault_hook_t)(bm_crash_record_v1 *rec, const uint32_t *frame, uint32_t exc_number);
void bm_diag_set_fault_hook(bm_fault_hook_t hook);

/* Fault entry from fault_entry.S. */
_Noreturn void bm_fault_c(uint32_t *frame, uint32_t exc_return, uint32_t reason);

/* Crash ring layout in flash sector 4: 1 KB slots, each starting with a
 * commit word written last (two-phase commit). 0xFFFFFFFF = free or torn. */
#define BM_CRASH_RING_SLOT 1024U
/* Records kept across the erase when the ring is full (BM-FLT-08). */
#define BM_CRASH_RING_KEEP         8U
#define BM_CRASH_RING_COMMIT_CRASH 0x43525348UL /* record type "HSRC" for crash records */
#define BM_CRASH_RING_COMMIT_LOG   0x474F4C45UL /* reserved for repo 3's event log */

#endif /* BM_DIAG_H */
