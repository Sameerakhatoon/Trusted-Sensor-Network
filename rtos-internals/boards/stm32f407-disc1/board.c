/*
 * board.c - STM32F407G-DISC1 board layer for the tk demos (spec 4.2 pin
 * table): 168 MHz from the 8 MHz HSE (PLL M=4 N=168 P=2 Q=7, flash 5 wait
 * states, RM0090 sections 6.3.2 and 3.5.1), USART2 on PA2/PA3 (AF7), trace
 * pins PE8 to PE13, LEDs PD12 to PD15, TIM5 as a free-running 84 MHz
 * reference, TIM2 as the periodic interrupt for tests.
 */
#include <stdint.h>

#include "board.h"
#include "tk.h"
#include "tk_board.h"

#define REG32(a) (*(volatile uint32_t *)(a))
#define RCC 0x40023800u
#define RCC_CR REG32(RCC + 0x00u)
#define RCC_PLLCFGR REG32(RCC + 0x04u)
#define RCC_CFGR REG32(RCC + 0x08u)
#define RCC_AHB1ENR REG32(RCC + 0x30u)
#define RCC_APB1ENR REG32(RCC + 0x40u)
#define FLASH_ACR REG32(0x40023C00u)
#define GPIOA 0x40020000u
#define GPIOD 0x40020C00u
#define GPIOE 0x40021000u
#define MODER(p) REG32((p) + 0x00u)
#define OSPEEDR(p) REG32((p) + 0x08u)
#define ODR(p) REG32((p) + 0x14u)
#define BSRR(p) REG32((p) + 0x18u)
#define AFRL(p) REG32((p) + 0x20u)
#define USART2 0x40004400u
#define USART_SR REG32(USART2 + 0x00u)
#define USART_DR REG32(USART2 + 0x04u)
#define USART_BRR REG32(USART2 + 0x08u)
#define USART_CR1 REG32(USART2 + 0x0Cu)
#define TIM2 0x40000000u
#define TIM5 0x40000C00u
#define TIM_CR1(t) REG32((t) + 0x00u)
#define TIM_DIER(t) REG32((t) + 0x0Cu)
#define TIM_SR(t) REG32((t) + 0x10u)
#define TIM_EGR(t) REG32((t) + 0x14u)
#define TIM_CNT(t) REG32((t) + 0x24u)
#define TIM_PSC(t) REG32((t) + 0x28u)
#define TIM_ARR(t) REG32((t) + 0x2Cu)
#define NVIC_ISER(n) REG32(0xE000E100u + 4u * (n))
#define NVIC_ICER(n) REG32(0xE000E180u + 4u * (n))
#define NVIC_ISPR(n) REG32(0xE000E200u + 4u * (n))
#define NVIC_IPR(n) (*(volatile uint8_t *)(0xE000E400u + (n)))
#define IRQ_TIM2 28
#define IRQ_SOFT 79 /* CRYP on the F415/417; unused on the F407 */

#define CORE_HZ 168000000u
#define REF_HZ 84000000u

static void (*irq_table[82])(void);
static uint32_t isr_depth;

static int wait_bit(volatile uint32_t *reg, uint32_t mask)
{
    for (uint32_t i = 0; i < 1000000u; i++) {
        if ((*reg & mask) != 0u) {
            return 0;
        }
    }
    return -1;
}

void board_clock_init(void)
{
    RCC_CR |= 1u << 16; /* HSEON */
    if (wait_bit(&RCC_CR, 1u << 17) != 0) {
        return; /* stay on HSI 16 MHz; the console banner will be wrong */
    }
    RCC_PLLCFGR = (4u << 0) | (168u << 6) | (0u << 16) | (1u << 22) | (7u << 24);
    RCC_CR |= 1u << 24; /* PLLON */
    (void)wait_bit(&RCC_CR, 1u << 25);
    FLASH_ACR = (1u << 8) | (1u << 9) | (1u << 10) | 5u; /* prefetch, I and D cache, 5 WS */
    RCC_CFGR = (RCC_CFGR & ~0xFCF3u) | (5u << 10) | (4u << 13) | 2u; /* APB1 /4, APB2 /2, PLL */
    for (uint32_t i = 0; i < 100000u && ((RCC_CFGR >> 2) & 3u) != 2u; i++) {
    }
}

void board_init(void)
{
    RCC_AHB1ENR |= (1u << 0) | (1u << 3) | (1u << 4); /* GPIOA, GPIOD, GPIOE */
    RCC_APB1ENR |= (1u << 0) | (1u << 3) | (1u << 17); /* TIM2, TIM5, USART2 */
    __asm volatile("dsb");
    /* PA2 USART2_TX, PA3 USART2_RX: AF7 */
    MODER(GPIOA) = (MODER(GPIOA) & ~(0xFu << 4)) | (0xAu << 4);
    AFRL(GPIOA) = (AFRL(GPIOA) & ~(0xFFu << 8)) | (0x77u << 8);
    /* PD12..PD15 LEDs, PE8..PE13 trace: outputs, high speed for the trace */
    MODER(GPIOD) = (MODER(GPIOD) & ~(0xFFu << 24)) | (0x55u << 24);
    MODER(GPIOE) = (MODER(GPIOE) & ~(0xFFFu << 16)) | (0x555u << 16);
    OSPEEDR(GPIOE) |= 0xFFFu << 16;
    USART_BRR = 0x16Du; /* 42 MHz / 115200 = 22.79: mantissa 22, fraction 13 */
    USART_CR1 = (1u << 13) | (1u << 3) | (1u << 2); /* UE, TE, RE */
    /* TIM5: 32-bit free-running reference at the 84 MHz timer clock */
    TIM_PSC(TIM5) = 0u;
    TIM_ARR(TIM5) = 0xFFFFFFFFu;
    TIM_EGR(TIM5) = 1u;
    TIM_CR1(TIM5) = 1u;
    tk_stack_set_seed(0xA3C59AC3u ^ TIM_CNT(TIM5));
}

void board_putc(char c)
{
    if (c == '\n') {
        board_putc('\r');
    }
    while ((USART_SR & (1u << 7)) == 0u) { /* TXE */
    }
    USART_DR = (uint32_t)(uint8_t)c;
}

__attribute__((noreturn)) void board_exit(int code)
{
    while ((USART_SR & (1u << 6)) == 0u) { /* TC: last byte on the wire */
    }
    board_leds(code == 0 ? 0x1u : 0x4u); /* green pass, red fail */
    for (;;) {
        __asm volatile("wfi");
    }
}

uint32_t board_ref_count(void) { return TIM_CNT(TIM5); }
uint32_t board_ref_hz(void) { return REF_HZ; }

/* LD4 green PD12, LD3 orange PD13, LD5 red PD14, LD6 blue PD15 */
void board_leds(uint32_t mask) { BSRR(GPIOD) = ((~mask & 0xFu) << (12 + 16)) | ((mask & 0xFu) << 12); }

void board_marker(bool on) { BSRR(GPIOE) = on ? (1u << 13) : (1u << (13 + 16)); }

void board_irq_setup(int irq, uint8_t prio)
{
    NVIC_IPR(irq) = prio;
    NVIC_ISER(irq / 32) = 1u << (irq % 32);
}

void board_irq_pend(int irq) { NVIC_ISPR(irq / 32) = 1u << (irq % 32); }
void board_irq_set_handler(int irq, void (*fn)(void)) { irq_table[irq] = fn; }

static void (*periodic_fn)(void);
static void tim2_isr(void)
{
    TIM_SR(TIM2) = 0u;
    if (periodic_fn != 0) {
        periodic_fn();
    }
}

void board_periodic_start(uint32_t period, uint8_t prio, void (*fn)(void))
{
    periodic_fn = fn;
    irq_table[IRQ_TIM2] = tim2_isr;
    TIM_CR1(TIM2) = 0u;
    TIM_PSC(TIM2) = 0u;
    TIM_ARR(TIM2) = period - 1u;
    TIM_EGR(TIM2) = 1u;
    TIM_SR(TIM2) = 0u;
    TIM_DIER(TIM2) = 1u;
    board_irq_setup(IRQ_TIM2, prio);
    TIM_CR1(TIM2) = 1u;
}

void board_periodic_stop(void)
{
    TIM_CR1(TIM2) = 0u;
    NVIC_ICER(IRQ_TIM2 / 32) = 1u << (IRQ_TIM2 % 32);
}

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
    while (soft_fn != 0) {
    }
}

/* PE11 high while any instrumented ISR runs, with a nesting count
 * (TA-TRC-02). */
void board_irq_dispatch(void)
{
    uint32_t ipsr;
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    uint32_t irq = (ipsr & 0x1FFu) - 16u;
    __asm volatile("cpsid i");
    if (isr_depth++ == 0u) {
        BSRR(GPIOE) = 1u << 11;
    }
    __asm volatile("cpsie i");
    if (irq < 82u && irq_table[irq] != 0) {
        irq_table[irq]();
    }
    __asm volatile("cpsid i");
    if (--isr_depth == 0u) {
        BSRR(GPIOE) = 1u << (11 + 16);
    }
    __asm volatile("cpsie i");
}

/* ---- tk port hooks: trace pins (TK-MEAS-03, TA-TRC-03) ------------------ */

uint32_t tk_board_core_hz(void) { return CORE_HZ; }
bool tk_board_has_dwt(void) { return true; }

/* One BSRR write sets and clears PE8..PE10 in the same bus cycle, so the
 * analyzer never sees an intermediate task ID. */
void tk_board_trace_task(uint8_t id)
{
    uint32_t set = (uint32_t)(id & 7u) << 8;
    uint32_t clr = (~(uint32_t)id & 7u) << (8 + 16);
    BSRR(GPIOE) = set | clr;
}

void tk_board_trace_tick(void)
{
    BSRR(GPIOE) = 1u << 12;
    BSRR(GPIOE) = 1u << (12 + 16);
}

void tk_board_trace_sleep(bool asleep) { BSRR(GPIOE) = asleep ? (1u << (12 + 16)) : (1u << 12); }

void tk_board_fatal(void) { board_exit(4); }

void HardFault_Handler(void)
{
    tk_print(tk_board_putc, "HARDFAULT cfsr=%08x hfsr=%08x\n", REG32(0xE000ED28u),
             REG32(0xE000ED2Cu));
    tk_print(tk_board_putc, "RESULT FAIL hardfault\n");
    board_exit(2);
}
