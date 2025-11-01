/* SPDX-License-Identifier: Apache-2.0 */
/*
 * GPIO driver (section 6.5, RM0090 GPIO chapter).
 *
 * Set and clear are single writes to BSRR (BM-GPIO-02): the low half sets,
 * the high half resets, and the write is atomic, so an interrupt cannot
 * corrupt another pin on the same port. bm_gpio_toggle() reads ODR before the
 * BSRR write, so a toggled pin must have a single owner.
 */
#ifndef BM_GPIO_H
#define BM_GPIO_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"
#include "bm_pins.h"
#include "bm_regs.h"

/* Enable the port clock (with the errata read-back) and configure one pin.
 * For outputs the initial level is written through BSRR before MODER switches
 * the pin to output, so the pin never glitches (BM-GPIO-01). */
bm_err_t bm_gpio_config(const bm_gpio_cfg_t *cfg) BM_MUST_CHECK;

static inline void bm_gpio_set(bm_port_t port, uint8_t pin)
{
    BM_WR(BM_GPIO_REGS(port)->BSRR, 1UL << pin);
}

static inline void bm_gpio_clear(bm_port_t port, uint8_t pin)
{
    BM_WR(BM_GPIO_REGS(port)->BSRR, 1UL << (pin + 16U));
}

static inline void bm_gpio_write(bm_port_t port, uint8_t pin, bool level)
{
    BM_WR(BM_GPIO_REGS(port)->BSRR, level ? (1UL << pin) : (1UL << (pin + 16U)));
}

void bm_gpio_toggle(bm_port_t port, uint8_t pin);
bool bm_gpio_read(bm_port_t port, uint8_t pin);
bool bm_gpio_read_output(bm_port_t port, uint8_t pin);

/* LCKR key sequence on the pins in mask, then verify LCKK reads back set
 * (BM-GPIO-04, RM0090 GPIO port configuration lock register). */
bm_err_t bm_gpio_lock(bm_port_t port, uint16_t mask) BM_MUST_CHECK;

/* Put every pin of a port that is not in used_mask in analog mode to cut
 * leakage (BM-GPIO-03). The SWD pins PA13, PA14 and SWO PB3 are always kept. */
void bm_gpio_park_unused(bm_port_t port, uint16_t used_mask);

/* Enable a port clock with the errata read-back. */
void bm_gpio_port_clock(bm_port_t port);

#endif /* BM_GPIO_H */
