/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Vector table and Reset_Handler for the STM32F407 (BM-STA-01 to BM-STA-04,
 * ADR-002).
 *
 * The core loads MSP from vector 0 and the reset handler address from vector 1
 * before running any code (ARMv7-M ARM, reset behaviour), so the table can be
 * a C array. Every interrupt handler is a weak alias of Default_Handler, which
 * lives in fault_entry.S and records the active vector number.
 */
#include <stdint.h>

#include "bm_bkp_map.h"
#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_irq.h"
#include "bm_sys.h"

/* Linker script symbols (stm32f407.ld.in). */
extern uint32_t __stack_top;
extern uint32_t __stack_limit;
extern uint32_t __vectors_start;
extern uint32_t __data_start, __data_end, __data_load;
extern uint32_t __ccm_data_start, __ccm_data_end, __ccm_data_load;
extern uint32_t __ramfunc_start, __ramfunc_end, __ramfunc_load;
extern uint32_t __bss_start, __bss_end;
extern uint32_t __ccm_bss_start, __ccm_bss_end;
extern uint32_t __dma_bss_start, __dma_bss_end;
extern uint32_t __sram2_bss_start, __sram2_bss_end;
typedef void (*bm_init_fn_t)(void);
extern bm_init_fn_t __preinit_array_start[], __preinit_array_end[];
extern bm_init_fn_t __init_array_start[], __init_array_end[];

int main(void);
void Reset_Handler(void);
void bm_clock_early_init(void);

/* Handlers implemented in fault_entry.S. */
void Default_Handler(void);
void NMI_Handler(void);
void HardFault_Handler(void);
void MemManage_Handler(void);
void BusFault_Handler(void);
void UsageFault_Handler(void);

/* System handlers that an application or RTOS port provides, and every
 * interrupt handler. fault_entry.S makes each one a weak alias of
 * Default_Handler: GCC's alias attribute needs its target in the same
 * translation unit, and Default_Handler is assembly. */
void SVC_Handler(void);
void DebugMon_Handler(void);
void PendSV_Handler(void);
void SysTick_Handler(void);

#define BM_DECLARE_IRQ_HANDLER(n, name) void name##_IRQHandler(void);
BM_IRQ_LIST(BM_DECLARE_IRQ_HANDLER)
#undef BM_DECLARE_IRQ_HANDLER

typedef union {
    void (*handler)(void);
    const uint32_t *stack_top;
} bm_vector_t;

#define BM_VECTOR_ENTRY(n, name) {.handler = name##_IRQHandler},

__attribute__((section(".isr_vector"), used))
const bm_vector_t g_bm_vectors[16 + BM_IRQ_COUNT] = {{.stack_top = &__stack_top},
                                                     {.handler = Reset_Handler},
                                                     {.handler = NMI_Handler},
                                                     {.handler = HardFault_Handler},
                                                     {.handler = MemManage_Handler},
                                                     {.handler = BusFault_Handler},
                                                     {.handler = UsageFault_Handler},
                                                     {.handler = 0},
                                                     {.handler = 0},
                                                     {.handler = 0},
                                                     {.handler = 0},
                                                     {.handler = SVC_Handler},
                                                     {.handler = DebugMon_Handler},
                                                     {.handler = 0},
                                                     {.handler = PendSV_Handler},
                                                     {.handler = SysTick_Handler},
                                                     BM_IRQ_LIST(BM_VECTOR_ENTRY)};
#undef BM_VECTOR_ENTRY

_Static_assert(sizeof g_bm_vectors == 98U * 4U, "F407 has 16 system vectors and 82 IRQs");

/* Pattern for stack painting; the stack report counts untouched words. */
#define BM_STACK_PAINT 0xA5A5A5A5UL

static void copy_words(uint32_t *dst, const uint32_t *end, const uint32_t *src)
{
    volatile uint32_t *d = dst;
    while (d < end) {
        *d++ = *src++;
    }
}

static void zero_words(uint32_t *dst, const uint32_t *end)
{
    volatile uint32_t *d = dst;
    while (d < end) {
        *d++ = 0U;
    }
}

__attribute__((noinline)) static void paint_stack(void)
{
    /* Paint from the stack limit up to 64 bytes below the current SP, because
     * this function itself is using the stack (section 6.2). */
    volatile uint32_t *p = &__stack_limit;
    const uint32_t *end = (const uint32_t *)(bm_get_msp() - 64U);
    while ((const uint32_t *)p < end) {
        *p++ = BM_STACK_PAINT;
    }
}

__attribute__((noreturn, used)) void Reset_Handler(void)
{
    /* 1. FPU access first: any VFP instruction before this is a NOCP
     *    UsageFault (BM-STA-03, BM-FPU-01). Direct store: no helper call. */
    *(volatile uint32_t *)0xE000ED88UL |= BM_SCB_CPACR_CP10_CP11_FULL;
    bm_dsb();
    bm_isb();

    /* 2. Initialised RAM images from flash. */
    copy_words(&__data_start, &__data_end, &__data_load);
    copy_words(&__ccm_data_start, &__ccm_data_end, &__ccm_data_load);
    copy_words(&__ramfunc_start, &__ramfunc_end, &__ramfunc_load);

    /* 3. Zeroed RAM. .noinit and the backup SRAM are left alone. */
    zero_words(&__bss_start, &__bss_end);
    zero_words(&__ccm_bss_start, &__ccm_bss_end);
    zero_words(&__dma_bss_start, &__dma_bss_end);
    zero_words(&__sram2_bss_start, &__sram2_bss_end);

    /* 4. Stack painting for the stack report. */
    paint_stack();

    /* 5. Clock tree, then the vector table base for this image. */
    bm_clock_early_init();
    BM_WR(BM_SCB->VTOR, (uint32_t)&__vectors_start);
    bm_dsb();
    bm_isb();

    /* 6. C constructors, if any. */
    for (bm_init_fn_t *fn = __preinit_array_start; fn < __preinit_array_end; ++fn) {
        (*fn)();
    }
    for (bm_init_fn_t *fn = __init_array_start; fn < __init_array_end; ++fn) {
        (*fn)();
    }

    (void)main();

    /* BM-STA-04: main must not return. Record why and reset. */
    bm_sys_reset(BM_SWRESET_MAIN_RETURNED);
}

/* Weak hook: the BSP clock module provides the real one. Images that do not
 * want the clock tree changed (a test of the reset state) leave it out. */
__attribute__((weak)) void bm_clock_early_init(void)
{
}

/* Weak C fault handler: services/diag provides the real one. This default
 * resets so a missing diag library still recovers. */
__attribute__((weak, noreturn)) void bm_fault_c(uint32_t *frame, uint32_t exc_return, uint32_t reason)
{
    (void)frame;
    (void)exc_return;
    (void)reason;
    bm_sys_reset(BM_SWRESET_CRASH);
}

/* Weak NMI hook: the clock module handles the clock security system NMI.
 * Returns nonzero when the NMI was handled and execution may continue. */
__attribute__((weak)) uint32_t bm_nmi_hook(void)
{
    return 0U;
}
