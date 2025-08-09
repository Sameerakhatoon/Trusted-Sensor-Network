/* SPDX-License-Identifier: Apache-2.0 */
/*
 * EXTI lines 0 to 15 (GPIO) and the internal lines 16 (PVD), 17 (RTC alarm)
 * and 22 (RTC wake-up) (section 6.6, RM0090 EXTI and SYSCFG chapters).
 *
 * Each GPIO line selects exactly one port through SYSCFG_EXTICRx, so PA0 (the
 * user button) and PE0 (accelerometer INT1) cannot both use EXTI0. The driver
 * refuses a second port on a mapped line with BM_ERR_BUSY (BM-IRQ-05).
 */
#ifndef BM_EXTI_H
#define BM_EXTI_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"
#include "bm_pins.h"

typedef enum {
    BM_EXTI_RISING = 1,
    BM_EXTI_FALLING = 2,
    BM_EXTI_BOTH = 3,
} bm_exti_edge_t;

typedef void (*bm_exti_cb_t)(uint8_t line, void *ctx);

#define BM_EXTI_LINE_PVD 16U
#define BM_EXTI_LINE_RTC_ALARM 17U
#define BM_EXTI_LINE_RTC_WKUP 22U

/* Map a GPIO line to a port, set the edges, clear any pending bit, unmask.
 * The callback runs in interrupt context after the pending bit is cleared. */
bm_err_t bm_exti_config(uint8_t line, bm_port_t port, bm_exti_edge_t edge, bm_exti_cb_t cb,
                        void *ctx) BM_MUST_CHECK;
/* Configure an internal line (16, 17, 22); the owning driver's IRQ handler
 * clears it with bm_exti_clear(). */
bm_err_t bm_exti_config_internal(uint8_t line, bm_exti_edge_t edge) BM_MUST_CHECK;
/* Enable the NVIC vector that serves a GPIO line, at a level from irq_prio.h. */
bm_err_t bm_exti_irq_enable(uint8_t line, uint8_t level) BM_MUST_CHECK;
void bm_exti_mask(uint8_t line);
void bm_exti_release(uint8_t line);
/* Clear a pending line: write 1 to that bit only, then read PR back so the
 * clear completes before exception return (BM-IRQ-06). */
void bm_exti_clear(uint8_t line);
bool bm_exti_pending(uint8_t line);
void bm_exti_software_trigger(uint8_t line);
/* Callback dispatch, called from the EXTI vectors; exported for host tests. */
void bm_exti_dispatch(uint32_t lines_mask);
uint32_t bm_exti_event_count(uint8_t line);

#endif /* BM_EXTI_H */
