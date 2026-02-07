/*
 * board.c - mps2-an386 board layer for the tk tests and demos.
 *
 * Peripherals (Arm AN385/AN386 and QEMU hw/arm/mps2.c): CMSDK APB UART0 at
 * 0x40004000, CMSDK APB timers at 0x40000000 (IRQ 8) and 0x40001000 (IRQ 9),
 * FPGA I/O with the LED register at 0x40028000. SYSCLK is 25 MHz. QEMU does
 * not model the DWT cycle counter, so CYCCNT is replaced by timer 1 run as a
 * free-running counter (counts down; converted to an up count here).
 * The run ends through Arm semihosting SYS_EXIT.
 */
#include <stdint.h>

#include "board.h"
#include "tk.h"
#include "tk_board.h"

#define REG32(a) (*(volatile uint32_t *)(a))
#define UART0_DATA REG32(0x40004000u)
#define UART0_STATE REG32(0x40004004u)
#define UART0_CTRL REG32(0x40004008u)
#define UART0_BAUD REG32(0x40004010u)
#define TIMER0 0x40000000u
#define TIMER1 0x40001000u
#define T_CTRL(t) REG32((t) + 0x0u)
#define T_VALUE(t) REG32((t) + 0x4u)
#define T_RELOAD(t) REG32((t) + 0x8u)
#define T_INTCLR(t) REG32((t) + 0xCu)
#define FPGA_LED REG32(0x40028000u)
#define NVIC_ISER(n) REG32(0xE000E100u + 4u * (n))
#define NVIC_ICER(n) REG32(0xE000E180u + 4u * (n))
#define NVIC_ISPR(n) REG32(0xE000E200u + 4u * (n))
#define NVIC_IPR(n) (*(volatile uint8_t *)(0xE000E400u + (n)))
#define IRQ_TIMER0 8

#define SYSCLK_HZ 25000000u

static void (*irq_table[48])(void);
static volatile uint32_t up_counter; /* timer 1 converted to an up count */

void board_init(void)
{
    UART0_BAUD = 16u;
    UART0_CTRL = 1u; /* TX enable */
    T_CTRL(TIMER1) = 0u;
    T_RELOAD(TIMER1) = 0xFFFFFFFFu;
    T_VALUE(TIMER1) = 0xFFFFFFFFu;
    T_CTRL(TIMER1) = 1u; /* enable, no interrupt: free-running reference */
}

uint32_t board_ref_count(void) { return 0xFFFFFFFFu - T_VALUE(TIMER1); }
uint32_t board_ref_hz(void) { return SYSCLK_HZ; }

void board_putc(char c)
{
    if (c == '\n') {
        board_putc('\r');
    }
    while ((UART0_STATE & 1u) != 0u) { /* TX buffer full */
    }
    UART0_DATA = (uint32_t)(uint8_t)c;
}

__attribute__((noreturn)) void board_exit(int code)
{
    /* SYS_EXIT (0x18) with ADP_Stopped_ApplicationExit (0x20026) exits QEMU
     * with status 0; any other reason exits with status 1. */
    register uint32_t r0 __asm("r0") = 0x18u;
    register uint32_t r1 __asm("r1") = code == 0 ? 0x20026u : 0x20023u;
    __asm volatile("bkpt #0xab" ::"r"(r0), "r"(r1) : "memory");
    for (;;) {
    }
}

void board_leds(uint32_t mask) { FPGA_LED = mask & 3u; }

void board_irq_setup(int irq, uint8_t prio)
{
    NVIC_IPR(irq) = prio;
    NVIC_ISER(irq / 32) = 1u << (irq % 32);
}

void board_irq_pend(int irq) { NVIC_ISPR(irq / 32) = 1u << (irq % 32); }

void board_irq_set_handler(int irq, void (*fn)(void)) { irq_table[irq] = fn; }

static void (*periodic_fn)(void);

static void timer0_isr(void)
{
    T_INTCLR(TIMER0) = 1u;
    if (periodic_fn != 0) {
        periodic_fn();
    }
}

void board_periodic_start(uint32_t period, uint8_t prio, void (*fn)(void))
{
    periodic_fn = fn;
    irq_table[IRQ_TIMER0] = timer0_isr;
    T_CTRL(TIMER0) = 0u;
    T_RELOAD(TIMER0) = period;
    T_VALUE(TIMER0) = period;
    board_irq_setup(IRQ_TIMER0, prio);
    T_CTRL(TIMER0) = 1u | (1u << 3); /* enable, interrupt enable */
}

void board_periodic_stop(void)
{
    T_CTRL(TIMER0) = 0u;
    NVIC_ICER(0) = 1u << IRQ_TIMER0;
}

#define IRQ_SOFT 20
static void (*volatile soft_fn)(void);

static void soft_isr(void)
{
    void (*f)(void) = soft_fn;
    soft_fn = 0;
    if (f != 0) {
        f();
    }
}

void board_irq_run(void (*fn)(void))
{
    soft_fn = fn;
    irq_table[IRQ_SOFT] = soft_isr;
    board_irq_setup(IRQ_SOFT, 0x60u);
    board_irq_pend(IRQ_SOFT);
    __asm volatile("dsb\n isb" ::: "memory");
    while (soft_fn != 0) { /* taken at once unless interrupts are masked */
    }
}

void board_marker(bool on) { FPGA_LED = (FPGA_LED & 1u) | (on ? 2u : 0u); }

void board_irq_dispatch(void)
{
    uint32_t ipsr;
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    uint32_t irq = (ipsr & 0x1FFu) - 16u;
    if (irq < 48u && irq_table[irq] != 0) {
        irq_table[irq]();
    }
}

/* ---- tk port hooks ---------------------------------------------------- */

uint32_t tk_board_core_hz(void) { return SYSCLK_HZ; }
bool tk_board_has_dwt(void) { return false; }
void tk_board_trace_task(uint8_t id) { FPGA_LED = id & 3u; }
void tk_board_fatal(void) { board_exit(4); }

/* ---- faults ------------------------------------------------------------ */

void HardFault_Handler(void)
{
    uint32_t cfsr = REG32(0xE000ED28u), hfsr = REG32(0xE000ED2Cu);
    tk_print(tk_board_putc, "HARDFAULT cfsr=%08x hfsr=%08x mmfar=%08x bfar=%08x\n", cfsr, hfsr,
             REG32(0xE000ED34u), REG32(0xE000ED38u));
    tk_print(tk_board_putc, "RESULT FAIL hardfault\n");
    board_exit(2);
}
