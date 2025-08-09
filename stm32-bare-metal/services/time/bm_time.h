/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Time base (section 6.7, ADR-011).
 *
 * Two backends, chosen at build time with BM_TIMEBASE:
 *   SYSTICK  1 kHz SysTick interrupt from HCLK (reload 168000 - 1), the
 *            bare-metal default (BM-TIME-01).
 *   TIM2     TIM2 free-running at 1 MHz, 32 bits, no interrupt, for when
 *            FreeRTOS owns SysTick or tickless idle stops it (BM-TIME-02).
 *
 * Both give bm_time_ms() (wraps after 49.7 days) and bm_time_us() (wraps after
 * 71.6 minutes). Every comparison uses unsigned subtraction, so deadlines work
 * across the wrap (BM-TIME-03). Drivers never read SysTick directly.
 */
#ifndef BM_TIME_H
#define BM_TIME_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_TIME_MAX_HOOKS 8U

typedef void (*bm_time_hook_t)(uint32_t now_ms);

bm_err_t bm_time_init(void) BM_MUST_CHECK;
uint32_t bm_time_ms(void);
uint32_t bm_time_us(void);

static inline uint32_t bm_time_elapsed(uint32_t start, uint32_t now)
{
    return now - start;
}

static inline bool bm_deadline_passed(uint32_t start, uint32_t timeout, uint32_t now)
{
    return bm_time_elapsed(start, now) >= timeout;
}

/* Functions called every millisecond from the tick (SysTick backend) or from
 * bm_time_poll() (TIM2 backend): the UART RX backstop poll, the I2C deadline
 * check, the button debounce. */
bm_err_t bm_time_add_hook(bm_time_hook_t hook) BM_MUST_CHECK;
/* TIM2 backend: run the hooks for every millisecond elapsed since the last
 * call. The SysTick backend runs them from the interrupt; calling this there
 * is harmless. */
void bm_time_poll(void);
/* SysTick backend: the interrupt body, exported for host tests. */
void bm_time_tick_isr(void);

/* Debounce filter (BM-TIME-06): a change is reported once the raw input has
 * been stable for BM_DEBOUNCE_MS consecutive 1 ms samples. Pure. */
#define BM_DEBOUNCE_MS 20U
typedef struct {
    bool stable;
    bool last_raw;
    uint8_t count;
} bm_debounce_t;
/* Returns true exactly once per accepted change; *pressed gets the state. */
bool bm_debounce_update(bm_debounce_t *d, bool raw, bool *pressed);

/* Debounced user button (PA0), sampled every 1 ms by a time hook. */
bm_err_t bm_button_init(void) BM_MUST_CHECK;
bool bm_button_pressed(void);
uint32_t bm_button_press_count(void);

#endif /* BM_TIME_H */
