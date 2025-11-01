/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Timers (section 6.16, RM0090 general-purpose timer chapters, AN4776).
 *
 *  - TIM4 CH1 to CH4 PWM on the LEDs (PD12 to PD15, AF2), PWM mode 1 with
 *    preload, an update event before the counter starts.
 *  - TIM3 CH1 PWM input mode on PB4 (AF2): IC1 rising, IC2 falling, slave
 *    reset on TI1FP1, 1 MHz count; period and high time in microseconds.
 *  - TIM5 CH4 internally connected to the LSI (TIM5_OR TI4_RMP = 01) to
 *    measure the LSI against the crystal-derived timer clock.
 *
 * APB1 timers run at 84 MHz, not 42 MHz, because the APB1 prescaler is 4
 * (RM0090 clock tree: timers get twice a divided APB clock), the most common
 * timer bug on this part. PB4 is NJTRST: fine with SWD, not with 4-wire JTAG
 * (ES0182 2.2.7).
 */
#ifndef BM_TIM_H
#define BM_TIM_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"

/* Pure (UT-TIM-01): prescaler and auto-reload for freq_hz from clk_hz with
 * ARR at most arr_max, frequency error under 0.1 percent, else BADARG. */
bm_err_t bm_tim_calc(uint32_t clk_hz, uint32_t freq_hz, uint16_t *psc, uint32_t *arr, uint32_t arr_max);

bm_err_t bm_pwm_init(uint8_t channel_mask) BM_MUST_CHECK;
/* ch 1 to 4; all channels share the timer's frequency. */
bm_err_t bm_pwm_set(uint8_t ch, uint32_t freq_hz, uint16_t duty_permille) BM_MUST_CHECK;
bm_err_t bm_pwm_duty(uint8_t ch, uint16_t duty_permille) BM_MUST_CHECK;

/* Count TIM4 update events, one per PWM period, from the TIM4 interrupt
 * (level BM_PRIO_TEST), for loopback tests against EXTI (HIL-IRQ-01). The
 * count keeps running; callers take differences. */
bm_err_t bm_pwm_count_periods(bool enable) BM_MUST_CHECK;
uint32_t bm_pwm_periods(void);
/* Core clock cycles since the current PWM period started: TIM4 CNT times
 * the prescaler times the HCLK to timer clock ratio. With PWM mode 1 the
 * channel output rises at the start of the period, so this is the time
 * since that edge (HIL-IRQ-02). */
uint32_t bm_pwm_period_cycles(void);
void bm_pwm_isr(void);

/* TIM14 periodic interrupt for bench tests (crc_busy, gpio_toggle_stress,
 * fpu_latency): cb runs from the update interrupt at level BM_PRIO_TEST. */
typedef void (*bm_tim_periodic_cb_t)(void *ctx);
bm_err_t bm_tim_periodic_start(uint32_t freq_hz, bm_tim_periodic_cb_t cb, void *ctx) BM_MUST_CHECK;
void bm_tim_periodic_stop(void);
/* Core clock cycles since the last TIM14 update event (interrupt latency
 * seen from the handler, 2-cycle resolution at PSC 0). */
uint32_t bm_tim_periodic_cycles(void);
void bm_tim_periodic_isr(void);

typedef void (*bm_ic_cb_t)(uint32_t period_us, uint32_t high_us, void *ctx);
bm_err_t bm_ic_init(bm_ic_cb_t cb, void *ctx) BM_MUST_CHECK;

typedef struct {
    uint32_t captures;
    uint32_t overcaptures;
    uint32_t range_errors;
    uint32_t last_period_us;
    uint32_t last_high_us;
    bm_err_t last_result; /* last capture: BM_OK or BM_ERR_RANGE; BM_ERR_STATE before any */
} bm_ic_stats_t;
void bm_ic_get_stats(bm_ic_stats_t *out);

/* Pure (UT-TIM-02): one input-capture interrupt. sr is TIM3_SR, ccr1 the
 * period capture, ccr2 the high-time capture. *overflowed carries the
 * update-event state between interrupts. Returns BM_OK with a result,
 * BM_ERR_RANGE when the counter overflowed between edges (signal slower
 * than the 65.5 ms window), BM_ERR_STATE when there was no capture. */
bm_err_t bm_ic_process(uint32_t sr, uint32_t ccr1, uint32_t ccr2, bool *overflowed, uint32_t *period_us,
                       uint32_t *high_us, bool *overcapture);
void bm_ic_isr(void);

/* LSI frequency through TIM5 CH4 against the 84 MHz timer clock, averaged
 * over 8 periods (BM-TIM-05). Starts the LSI if needed. */
bm_err_t bm_lsi_measure(uint32_t *lsi_hz) BM_MUST_CHECK;

#endif /* BM_TIM_H */
