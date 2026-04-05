/*
 * board.c - QEMU virt (riscv32) board layer for the tk tests: NS16550 UART0
 * at 0x10000000, the sifive_test exit device at 0x00100000, the CLINT
 * machine timer as the reference counter (hw/riscv/virt.c memory map).
 */
#include <stdint.h>

#include "board.h"
#include "tk.h"
#include "tk_rv_board.h"

#define UART_THR (*(volatile uint8_t *)0x10000000u)
#define UART_LSR (*(volatile uint8_t *)0x10000005u)
#define TEST_DEV (*(volatile uint32_t *)0x00100000u)

void board_init(void) {}

void board_putc(char c)
{
    while ((UART_LSR & 0x20u) == 0u) { /* THR empty */
    }
    UART_THR = (uint8_t)c;
}

__attribute__((noreturn)) void board_exit(int code)
{
    TEST_DEV = code == 0 ? 0x5555u : (((uint32_t)code << 16) | 0x3333u);
    for (;;) {
    }
}

uint32_t board_ref_count(void) { return (uint32_t)tk_rv_mtime(); }
uint32_t board_ref_hz(void) { return 10000000u; }

/* No spare interrupt lines on this machine: an "ISR" runs from the next
 * timer trap instead (tk_board_tick_hook). */
static void (*volatile soft_fn)(void);

void tk_board_tick_hook(void)
{
    void (*f)(void) = soft_fn;
    if (f != 0) {
        soft_fn = 0;
        f();
    }
}

void board_irq_run(void (*fn)(void))
{
    soft_fn = fn;
    while (soft_fn != 0) {
    }
}

void board_irq_setup(int irq, uint8_t prio)
{
    (void)irq;
    (void)prio;
}
void board_irq_pend(int irq) { (void)irq; }
void board_irq_set_handler(int irq, void (*fn)(void))
{
    (void)irq;
    (void)fn;
}
void board_periodic_start(uint32_t period, uint8_t prio, void (*fn)(void))
{
    (void)period;
    (void)prio;
    (void)fn;
}
void board_periodic_stop(void) {}
void board_leds(uint32_t mask) { (void)mask; }
void board_marker(bool on) { (void)on; }

void tk_board_fatal(void) { board_exit(4); }
