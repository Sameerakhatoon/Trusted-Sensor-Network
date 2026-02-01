/*
 * startup.c - reset and vector table for QEMU's mps2-an386 (Arm MPS2 FPGA
 * image AN386: Cortex-M4 with FPU and MPU). Memory map from QEMU's
 * hw/arm/mps2.c and Arm AN386: ZBT SSRAM1 at 0x00000000 holds code and the
 * vector table, SSRAM2/3 at 0x20000000 holds data.
 */
#include <stdint.h>

extern uint32_t __msp_top[];
extern uint32_t _sidata[], _sdata[], _edata[], _sbss[], _ebss[];
extern int main(void);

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

/* 16 system vectors and 48 external interrupts, all routed through one
 * dispatcher that reads IPSR, so tests can install handlers at run time. */
__attribute__((section(".vectors"), used)) const vec_t vector_table[16 + 48] = {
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
    [16 ... 63] = board_irq_dispatch,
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
    /* CPACR: CP10 and CP11 full access before any FP instruction. */
    *(volatile uint32_t *)0xE000ED88u |= 0xFu << 20;
    __asm volatile("dsb\n isb");
    (void)main();
    for (;;) {
    }
}

void Default_Handler(void)
{
    for (;;) {
    }
}
