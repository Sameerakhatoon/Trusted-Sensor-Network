/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Comparison application for the MCUboot M10 measurement. It raises PE10
 * (TP_JUMP in this project's trace map, spec 4.2) as the first thing it does,
 * so that the logic analyser measures reset-to-first-instruction on the same
 * edge for MCUboot and for this bootloader (SB-CMP-02). Then it confirms its
 * own image, so neither direct-XIP revert nor swap rolls it back, and blinks
 * the green LED so a human can see it booted.
 *
 * This is measurement scaffolding, not product code. It is built only by
 * comparison/mcuboot/build.sh with a Zephyr workspace; the repo's own CMake
 * build never compiles it.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/dt-bindings/gpio/gpio.h>
#include <zephyr/sys/reboot.h>

#if __has_include(<zephyr/dfu/mcuboot.h>)
#include <zephyr/dfu/mcuboot.h>
#endif

/* PE10 and the on-board green LED (PD12) by raw port for an early toggle. */
#define GPIOE_BSRR (*(volatile uint32_t *)0x40021018u)
#define GPIOD_BSRR (*(volatile uint32_t *)0x40020C18u)
#define RCC_AHB1ENR (*(volatile uint32_t *)0x40023830u)
#define GPIOE_MODER (*(volatile uint32_t *)0x40021000u)
#define GPIOD_MODER (*(volatile uint32_t *)0x40020C00u)

static inline void trace_jump_pin_high(void)
{
	RCC_AHB1ENR |= (1u << 4) | (1u << 3); /* GPIOE, GPIOD clocks */
	GPIOE_MODER |= (1u << (10 * 2));      /* PE10 output */
	GPIOE_BSRR = (1u << 10);              /* PE10 high: the measured edge */
}

int main(void)
{
	trace_jump_pin_high();

#if __has_include(<zephyr/dfu/mcuboot.h>)
	/* Confirm this image so revert/swap keeps it. */
	(void)boot_write_img_confirmed();
#endif

	GPIOD_MODER |= (1u << (12 * 2)); /* PD12 (green LED) output */
	for (;;) {
		GPIOD_BSRR = (1u << 12);
		k_msleep(500);
		GPIOD_BSRR = (1u << (12 + 16));
		k_msleep(500);
	}
	return 0;
}
</content>
