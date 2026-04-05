/*
 * board.h - the small board interface the tk demos and on-target tests use.
 * Implemented by boards/mps2-an386, boards/qemu-virt-rv32 and
 * boards/stm32f407-disc1. Product firmware does not use it.
 */
#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

void board_init(void);
void board_putc(char c);
void board_puts(const char *s);
/* End the run: QEMU exits with the code; on a board, LEDs and a halt. */
void board_exit(int code) __attribute__((noreturn));

/* Independent free-running reference counter (not the tick) and its rate. */
uint32_t board_ref_count(void);
uint32_t board_ref_hz(void);

/* Spare interrupt lines for ISR tests (Cortex-M boards). */
void board_irq_setup(int irq, uint8_t prio);
void board_irq_pend(int irq);
/* A periodic hardware interrupt that calls `fn`, period in reference counts. */
void board_periodic_start(uint32_t period, uint8_t prio, void (*fn)(void));
void board_periodic_stop(void);
/* LEDs or GPIO for demos: bit i drives LED i. */
void board_leds(uint32_t mask);

/* Run fn once in interrupt context in the kernel-aware band, as soon as
 * possible (a pended spare IRQ on Cortex-M; the next tick trap on RISC-V).
 * Returns after fn has run. */
void board_irq_run(void (*fn)(void));
/* Install a handler for a spare external interrupt (Cortex-M boards). */
void board_irq_set_handler(int irq, void (*fn)(void));
/* The experiment marker pin (PE13 on the Discovery, TA-TRC-03). */
void board_marker(bool on);

#endif
