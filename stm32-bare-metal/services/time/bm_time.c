/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_time.h"

#include <stddef.h>

#include "bm_clock.h"
#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_gpio.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"
#include "mb997.h"

#if !defined(BM_TIMEBASE_TIM2)
#define BM_TIMEBASE_TIM2 0
#endif

static bm_time_hook_t s_hooks[BM_TIME_MAX_HOOKS];
static uint32_t s_hook_count;

bm_err_t bm_time_add_hook(bm_time_hook_t hook)
{
    if (hook == NULL) {
        return BM_ERR_BADARG;
    }
    for (uint32_t i = 0U; i < s_hook_count; i++) {
        if (s_hooks[i] == hook) {
            return BM_OK;
        }
    }
    if (s_hook_count >= BM_TIME_MAX_HOOKS) {
        return BM_ERR_NOSPACE;
    }
    s_hooks[s_hook_count] = hook;
    s_hook_count++;
    return BM_OK;
}

static void run_hooks(uint32_t now_ms)
{
    for (uint32_t i = 0U; i < s_hook_count; i++) {
        s_hooks[i](now_ms);
    }
}

#if BM_TIMEBASE_TIM2

/* TIM2: 32-bit, clocked at TIMCLK1 = 84 MHz (APB1 prescaler 4, so twice
 * PCLK1); PSC 83 gives 1 MHz. Milliseconds are accumulated in software from
 * the microsecond counter, so the counter needs reading once per 71 minutes. */
static uint32_t s_last_us;
static uint32_t s_ms;
static uint32_t s_us_rem;
static uint32_t s_hook_ms;

bm_err_t bm_time_init(void)
{
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_TIM2EN);
    bm_tim_regs_t *t = BM_TIM(BM_TIM2_BASE);
    BM_WR(t->CR1, 0U);
    BM_WR(t->PSC, (bm_clock_hz(BM_CLK_TIMCLK1) / 1000000UL) - 1U);
    BM_WR(t->ARR, 0xFFFFFFFFUL);
    BM_WR(t->EGR, BM_TIM_EGR_UG);
    BM_WR(t->SR, 0U);
    BM_WR(t->CR1, BM_TIM_CR1_CEN);
    s_last_us = 0U;
    s_ms = 0U;
    s_us_rem = 0U;
    s_hook_ms = 0U;
    return BM_OK;
}

uint32_t bm_time_us(void)
{
    return BM_RD(BM_TIM(BM_TIM2_BASE)->CNT);
}

uint32_t bm_time_ms(void)
{
    const uint32_t prev = bm_crit_enter();
    const uint32_t now = bm_time_us();
    const uint32_t delta = (now - s_last_us) + s_us_rem;
    s_last_us = now;
    s_ms += delta / 1000U;
    s_us_rem = delta % 1000U;
    const uint32_t ms = s_ms;
    bm_crit_exit(prev);
    return ms;
}

void bm_time_poll(void)
{
    const uint32_t now = bm_time_ms();
    while (s_hook_ms != now) {
        s_hook_ms++;
        run_hooks(s_hook_ms);
    }
}

void bm_time_tick_isr(void)
{
}

#else /* SysTick backend */

/* Global so Renode tests can read it by symbol (RN-TIME-01). */
volatile uint32_t g_bm_time_ms;
#define s_ms g_bm_time_ms

bm_err_t bm_time_init(void)
{
    const uint32_t reload = (bm_clock_hz(BM_CLK_HCLK) / 1000U) - 1U;
    if (reload > 0x00FFFFFFUL) {
        return BM_ERR_RANGE;
    }
    BM_WR(BM_SYSTICK->CTRL, 0U);
    BM_WR(BM_SYSTICK->LOAD, reload);
    BM_WR(BM_SYSTICK->VAL, 0U);
    (void)bm_nvic_enable(BM_IRQ_SYSTICK, BM_PRIO_SYSTICK);
    BM_WR(BM_SYSTICK->CTRL, BM_SYSTICK_CTRL_CLKSOURCE | BM_SYSTICK_CTRL_TICKINT | BM_SYSTICK_CTRL_ENABLE);
    return BM_OK;
}

uint32_t bm_time_ms(void)
{
    return s_ms; /* a 32-bit read is atomic on the Cortex-M4 */
}

uint32_t bm_time_us(void)
{
    const uint32_t per_us = bm_clock_hz(BM_CLK_HCLK) / 1000000UL;
    const uint32_t load = BM_RD(BM_SYSTICK->LOAD);
    uint32_t ms;
    uint32_t val;
    bool pending;
    do {
        ms = s_ms;
        val = BM_RD(BM_SYSTICK->VAL);
        pending = (BM_RD(BM_SCB->ICSR) & BM_SCB_ICSR_PENDSTSET) != 0U;
    } while (ms != s_ms);
    /* A tick that has wrapped but not yet been serviced adds one ms. */
    if (pending) {
        ms++;
        val = BM_RD(BM_SYSTICK->VAL);
    }
    return (ms * 1000U) + ((load - val) / ((per_us == 0U) ? 1U : per_us));
}

void bm_time_tick_isr(void)
{
    s_ms = s_ms + 1U;
    run_hooks(s_ms);
}

void bm_time_poll(void)
{
}

void SysTick_Handler(void);
void SysTick_Handler(void)
{
    bm_time_tick_isr();
}

#endif

bool bm_debounce_update(bm_debounce_t *d, bool raw, bool *pressed)
{
    if (raw != d->last_raw) {
        d->last_raw = raw;
        d->count = 0U;
        return false;
    }
    if (raw == d->stable) {
        d->count = 0U;
        return false;
    }
    d->count++;
    if (d->count >= BM_DEBOUNCE_MS) {
        d->stable = raw;
        d->count = 0U;
        if (pressed != NULL) {
            *pressed = raw;
        }
        return true;
    }
    return false;
}

static bm_debounce_t s_button;
static volatile uint32_t s_presses;

static void button_hook(uint32_t now_ms)
{
    (void)now_ms;
    bool pressed = false;
    const bm_gpio_cfg_t *pin = bm_board_pin(BM_PIN_BUTTON);
    if (bm_debounce_update(&s_button, bm_gpio_read(pin->port, pin->pin), &pressed) && pressed) {
        s_presses++;
    }
}

bm_err_t bm_button_init(void)
{
    /* EXTI0 belongs to the accelerometer (section 4.3): the button is
     * sampled every millisecond instead of using an interrupt. */
    bm_err_t err = bm_gpio_config(bm_board_pin(BM_PIN_BUTTON));
    if (err != BM_OK) {
        return err;
    }
    return bm_time_add_hook(button_hook);
}

bool bm_button_pressed(void)
{
    return s_button.stable;
}

uint32_t bm_button_press_count(void)
{
    return s_presses;
}
