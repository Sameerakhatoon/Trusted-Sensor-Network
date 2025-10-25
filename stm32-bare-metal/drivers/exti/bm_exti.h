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

#define BM_EXTI_LINE_PVD       16U
#define BM_EXTI_LINE_RTC_ALARM 17U
#define BM_EXTI_LINE_RTC_WKUP  22U

/* Map a GPIO line to a port, set the edges, clear any pending bit, unmask.
 * The callback runs in interrupt context after the pending bit is cleared. */
bm_err_t bm_exti_config(uint8_t line, bm_port_t port, bm_exti_edge_t edge, bm_exti_cb_t cb, void *ctx) BM_MUST_CHECK;
/* Configure an internal line (16, 17, 22); the owning driver's IRQ handler
 * clears it with bm_exti_clear(). */
bm_err_t bm_exti_config_internal(uint8_t line, bm_exti_edge_t edge) BM_MUST_CHECK;
/* Enable the NVIC vector that serves a GPIO line, at a level from irq_prio.h. */
bm_err_t bm_exti_irq_enable(uint8_t line, uint8_t level) BM_MUST_CHECK;
void bm_exti_mask(uint8_t line);
void bm_exti_release(uint8_t line);

/* Time-shared GPIO line (BM-IRQ-05 still refuses an accidental second
 * port in bm_exti_config). bm_exti_handover() saves the line's current
 * owner (port, edges, mask, callback) in *saved and gives the line to
 * another port with no callback; bm_exti_restore() gives it back: clears
 * the borrower's pending bit, restores the owner's mapping, edges and
 * callback, and, when the owner's pin is already at its active level (an
 * edge that happened while the line was lent out, for example a latched
 * sensor interrupt), marks the line pending in software and pends its NVIC
 * interrupt, so the owner's callback still runs once interrupts are
 * enabled (not through SWIER: see bm_exti.c). Used by bm_pwr_stop() to borrow
 * EXTI 0 from the accelerometer INT1 (PE0) for the CAN1 RX wake (PD0). */
typedef struct {
    uint8_t line;
    uint8_t port; /* BM_PORT_xxx, or 0xFF when the line had no owner */
    bm_exti_edge_t edge;
    bool unmasked;
    bm_exti_cb_t cb;
    void *ctx;
} bm_exti_owner_t;
bm_err_t bm_exti_handover(uint8_t line, bm_port_t port, bm_exti_edge_t edge, bm_exti_owner_t *saved) BM_MUST_CHECK;
void bm_exti_restore(const bm_exti_owner_t *saved);
/* For each owned, unmasked GPIO line in lines whose pin is at its active
 * level (high for a rising edge, low for a falling one), mark the line
 * pending in software and pend its NVIC vector, so the owner's callback runs
 * once. For latched level sources on edge-triggered lines (a sensor INT that
 * stays high until read): an edge missed while the core slept or the line
 * was lent out would otherwise never come again. Called by bm_pwr_stop()
 * after every wake and by bm_exti_restore(). */
void bm_exti_replay_active(uint32_t lines);
/* Run a GPIO line's callback once from a fresh interrupt: mark it pending in
 * software and pend its NVIC vector (a driver continuing work in a new
 * interrupt instead of nesting, for example the accelerometer FIFO drain). */
void bm_exti_pend_soft(uint8_t line);
/* Clear a pending line: write 1 to that bit only, then read PR back so the
 * clear completes before exception return (BM-IRQ-06). */
void bm_exti_clear(uint8_t line);
bool bm_exti_pending(uint8_t line);
void bm_exti_software_trigger(uint8_t line);
/* Callback dispatch, called from the EXTI vectors; exported for host tests. */
void bm_exti_dispatch(uint32_t lines_mask);
uint32_t bm_exti_event_count(uint8_t line);

#endif /* BM_EXTI_H */
