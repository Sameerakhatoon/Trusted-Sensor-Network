/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Bench hooks for the hardware tests (test/hil), built only in the fw-hil
 * preset (TSN_HIL_HOOKS=1, development profile). Never in a dev or prod
 * image: the hooks erase sectors, program OTP block 15 and fault on
 * purpose. Triggers come from RTC_BKP2R, written by the test over SWD, and
 * are cleared before they act so a trigger fires exactly once.
 *
 *   "MPU0"         jump into SRAM: MemManage (execute-never), HIL-13
 *   "MPU1"         recurse into the stack guard: MemManage, HIL-13
 *   "VLOW"         report VDD as 2,500 mV to the UDS voltage gate, HIL-15
 *   "OTP1"         program one more byte of the OTP block 15 counter, HIL-17
 *   "FL" + sector  time one erase and one 1 KB program of that sector, HIL-05
 * Every boot of fw-hil also logs a PERF line before the jump (HIL-04).
 */
#ifndef TSN_HIL_HOOKS_H
#define TSN_HIL_HOOKS_H

#include <stdbool.h>
#include <stdint.h>

#if defined(TSN_HIL_HOOKS) && (TSN_HIL_HOOKS != 0)
void hil_early(void);                 /* after hal_init: paint stack, take trigger, MPU faults */
void hil_bench(void);                 /* after the links are up: FLASHT, OTP15 */
bool hil_vdd_low(void);               /* "VLOW" was requested this boot */
void hil_report(uint32_t verify_cycles); /* PERF line, just before the handoff */
#else
static inline void hil_early(void) {}
static inline void hil_bench(void) {}
static inline bool hil_vdd_low(void)
{
    return false;
}
static inline void hil_report(uint32_t verify_cycles)
{
    (void)verify_cycles;
}
#endif

#endif /* TSN_HIL_HOOKS_H */
