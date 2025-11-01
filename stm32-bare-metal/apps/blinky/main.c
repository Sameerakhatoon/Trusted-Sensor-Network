/* SPDX-License-Identifier: Apache-2.0 */
/*
 * blinky: the smallest image that proves reset to main works at 168 MHz.
 * Toggles the green LED (PD12) every 250 ms from the SysTick time base, and
 * keeps a heartbeat counter the Renode test reads through the monitor.
 */
#include <stdint.h>

#include "bm_clock.h"
#include "bm_cpu.h"
#include "bm_gpio.h"
#include "bm_nvic.h"
#include "bm_time.h"
#include "mb997.h"

volatile uint32_t g_blinky_toggles;
volatile uint32_t g_blinky_clock_status;

int main(void)
{
    g_blinky_clock_status = (uint32_t)bm_clock_status();
    bm_nvic_init();
    if (bm_time_init() != BM_OK) {
        for (;;) {
        }
    }

    bm_gpio_cfg_t led = *bm_board_pin(BM_PIN_LED_GREEN);
    led.mode = BM_GPIO_MODE_OUT; /* plain output here; PWM comes with TIM4 */
    bm_ignore(bm_gpio_config(&led));

    uint32_t last = bm_time_ms();
    for (;;) {
        const uint32_t now = bm_time_ms();
        if (bm_deadline_passed(last, 250U, now)) {
            last = now;
            bm_gpio_toggle(led.port, led.pin);
            g_blinky_toggles++;
        }
        bm_wfi();
    }
}
