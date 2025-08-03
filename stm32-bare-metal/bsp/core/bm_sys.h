/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Core system helpers shared by every layer: peripheral clock enable with the
 * errata dummy read, bounded flag waits on the DWT cycle counter, backup
 * domain access, software reset with a reason, and the silicon ID.
 */
#ifndef BM_SYS_H
#define BM_SYS_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_bkp_map.h"
#include "bm_err.h"

/* Current HCLK in Hz. bm_clock_init() keeps it up to date; it starts at the
 * 16 MHz HSI frequency the core runs on after reset (RM0090 RCC chapter). */
extern uint32_t g_bm_hclk_hz;

/* Enable a peripheral clock: set mask in *enr, then read the register back.
 * RCC errata: a peripheral is accessible only some cycles after its clock is
 * enabled; the read-back provides the delay (ES0182, RCC section). */
void bm_rcc_enable(volatile uint32_t *enr, uint32_t mask);
void bm_rcc_disable(volatile uint32_t *enr, uint32_t mask);
/* Pulse a peripheral reset bit in an RCC xxxRSTR register. */
void bm_rcc_reset(volatile uint32_t *rstr, uint32_t mask);

/* DWT cycle counter (BM-TIME-04). bm_dwt_init() is idempotent and runs at
 * every boot because a debugger can change TRCENA. */
void bm_dwt_init(void);
uint32_t bm_dwt_cycles(void);

/* Wait until (*reg & mask) == expected, bounded by timeout_us measured on the
 * cycle counter, with an iteration cap as a second bound in case the counter
 * is not running. Returns BM_OK or BM_ERR_TIMEOUT. */
bm_err_t bm_wait_reg(const volatile uint32_t *reg, uint32_t mask, uint32_t expected,
                     uint32_t timeout_us) BM_MUST_CHECK;

/* Busy-wait (BM-TIME-05). Accurate to 1 us plus call overhead on silicon. */
void bm_delay_us(uint32_t us);

/* Backup domain write access: PWR clock, DBP, dummy read (BM-RTC-01). */
void bm_bkp_unlock(void);
uint32_t bm_bkp_read(uint8_t idx);
void bm_bkp_write(uint8_t idx, uint32_t value);
/* Enable the backup SRAM clock (and DBP). Safe to call from a fault handler. */
void bm_bkpsram_enable(void);

/* Record a reason in BKP4R and reset through AIRCR.SYSRESETREQ. */
_Noreturn void bm_sys_reset(bm_swreset_reason_t reason);

/* DBGMCU_IDCODE: DEV_ID (bits 0 to 11, 0x413 for the F405/407) and REV_ID
 * (bits 16 to 31). */
uint32_t bm_sys_idcode(void);

/* True when a debugger has enabled halting debug (DHCSR.C_DEBUGEN). */
bool bm_sys_debugger_attached(void);

#endif /* BM_SYS_H */
