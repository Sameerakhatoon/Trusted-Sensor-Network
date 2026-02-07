/*
 * startup.c - reset and vectors for the tk demos on the STM32F407G-DISC1.
 *
 * The product firmware uses repo 1's startup; the teaching-kernel demos keep
 * this small one so the kernel can be read without the product stack.
 * Vector table layout: ARMv7-M ARM B1.5.3 and RM0090 section 12.2 (82
 * maskable interrupts on the F405/407).
 */
#include <stdint.h>

extern uint32_t __msp_top[];
extern uint32_t _sidata[], _sdata[], _edata[], _sbss[], _ebss[];
extern int main(void);
void board_clock_init(void);

void Reset_Handler(void);
void Default_Handler(void);
void HardFault_Handler(void);

#define WEAK_ALIAS __attribute__((weak, alias("Default_Handler")))
void NMI_Handler(void) WEAK_ALIAS;
void MemManage_Handler(void) WEAK_ALIAS;
void BusFault_Handler(void) WEAK_ALIAS;
void UsageFault_Handler(void) WEAK_ALIAS;
void SVC_Handler(void) WEAK_ALIAS;
void DebugMon_Handler(void) WEAK_ALIAS;
void PendSV_Handler(void) WEAK_ALIAS;
void SysTick_Handler(void) WEAK_ALIAS;
void board_irq_dispatch(void);

typedef void (*vec_t)(void);

__attribute__((section(".vectors"), used)) const vec_t vector_table[16 + 82] = {
    (vec_t)(uintptr_t)__msp_top,
    Reset_Handler,
    NMI_Handler,
    HardFault_Handler,
    MemManage_Handler,
    BusFault_Handler,
    UsageFault_Handler,
    0, 0, 0, 0,
    SVC_Handler,
    DebugMon_Handler,
    0,
    PendSV_Handler,
    SysTick_Handler,
    [16 ... 97] = board_irq_dispatch,
};

void Reset_Handler(void)
{
    __asm volatile("cpsid i");
    uint32_t *s = _sidata;
    for (uint32_t *d = _sdata; d < _edata;) {
        *d++ = *s++;
    }
    for (uint32_t *d = _sbss; d < _ebss;) {
        *d++ = 0u;
    }
    *(volatile uint32_t *)0xE000ED88u |= 0xFu << 20; /* CPACR: CP10, CP11 */
    __asm volatile("dsb\n isb");
    *(volatile uint32_t *)0xE000ED08u = (uint32_t)(uintptr_t)vector_table; /* VTOR */
    board_clock_init();
    (void)main();
    for (;;) {
    }
}

void Default_Handler(void)
{
    for (;;) {
    }
}
