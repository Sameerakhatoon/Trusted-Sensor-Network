/* SPDX-License-Identifier: Apache-2.0 */
/*
 * NVIC, system handler priorities and critical sections (section 6.6).
 *
 * The STM32F4 implements the top four bits of each 8-bit priority field, so
 * level n is written as n << 4: level 5 is 0x50 (UT-IRQ-02). Priority 0 is the
 * most urgent, and BASEPRI 0 masks nothing. PRIGROUP 3 makes all four bits
 * preemption priority with no sub-priority (BM-IRQ-01, PM0214 AIRCR).
 */
#ifndef BM_NVIC_H
#define BM_NVIC_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"
#include "bm_irq.h"
#include "irq_prio.h"

#define BM_NVIC_PRIGROUP 3U

/* Pure helpers (host tested). */
static inline uint8_t bm_nvic_level_to_byte(uint8_t level)
{
    return (uint8_t)((level & 0x0FU) << (8U - BM_PRIO_BITS));
}
uint32_t bm_nvic_aircr_value(uint32_t current_aircr);

/* Set PRIGROUP, enable the configurable faults (SHCSR MEMFAULTENA,
 * BUSFAULTENA, USGFAULTENA) at level 0, and put PendSV and SysTick at 15. */
void bm_nvic_init(void);

/* Enable an interrupt at a level from irq_prio.h. irq < 0 sets a system
 * handler priority instead. Returns BM_ERR_BADARG for a level above 15. */
bm_err_t bm_nvic_enable(int irq, uint8_t level);
/* As bm_nvic_enable, for a source whose handler calls RTOS services: levels
 * 0 to 4 are refused with BM_ERR_BADARG (BM-IRQ-03, UT-IRQ-03). */
bm_err_t bm_nvic_enable_rtos(int irq, uint8_t level);
void bm_nvic_disable(int irq);
void bm_nvic_set_pending(int irq);
void bm_nvic_clear_pending(int irq);
bool bm_nvic_is_enabled(int irq);
uint8_t bm_nvic_get_level(int irq);

/* Critical sections (BM-IRQ-07). bm_crit_enter() raises BASEPRI to level 5,
 * masking only RTOS-aware interrupts, never lowering an existing mask, and
 * returns the previous BASEPRI for bm_crit_exit(). Nesting works because each
 * exit restores exactly what its enter saw. */
uint32_t bm_crit_enter(void);
void bm_crit_exit(uint32_t prev);
/* Block every maskable interrupt (PRIMASK). Use only where levels 0 to 4 must
 * also be held off. */
uint32_t bm_crit_enter_all(void);
void bm_crit_exit_all(uint32_t prev);

#endif /* BM_NVIC_H */
