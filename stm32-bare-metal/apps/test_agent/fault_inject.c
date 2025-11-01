/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Fault injection for FI-FLT-*, FI-MPU-* and FI-WDG-* (spec section 7.6).
 * Test builds only: this file is not compiled into release images
 * (ADR-012, BLD-REL-01 checks for the bm_fi_ symbols).
 *
 * Addresses come from volatile variables so the compiler cannot prove the
 * access is undefined and replace it with something else.
 */
#include <stdint.h>
#include <string.h>

#include "bm_assert.h"
#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "fault_inject.h"

static volatile uintptr_t s_null = 0U;
static volatile uintptr_t s_unmapped = 0xA0000000UL;
static volatile uintptr_t s_bad_stack = 0x30000000UL;
static volatile int32_t s_zero = 0;
static volatile uint32_t s_sink;
volatile uint32_t g_bm_fi_recursion_canary;

static void target_fn(void)
{
    s_sink++;
}

__attribute__((noinline)) static uint32_t recurse(uint32_t depth)
{
    volatile uint8_t big[128];
    if (depth == 0xFFFFFFFFUL) {
        return 0U; /* never reached: the stack guard stops the recursion */
    }
    big[0] = (uint8_t)depth;
    big[127] = (uint8_t)(depth >> 8);
    return recurse(depth + 1U) + big[0] + big[127];
}

/* Executable bytes copied to SRAM: "bx lr" (0x4770). */
static uint16_t s_ram_code[4] __attribute__((aligned(4)));

typedef struct {
    uint32_t a, b, c, d;
} four_words_t;

void TIM7_IRQHandler(void);
void TIM7_IRQHandler(void)
{
    /* FI-FLT-06, assert from an ISR: pended by bm_fi_inject(). */
    BM_ASSERT(s_zero != 0);
}

void bm_fi_inject(bm_fi_kind_t kind)
{
    switch (kind) {
    case BM_FI_NULL_READ:
        s_sink = *(volatile uint32_t *)s_null;
        break;
    case BM_FI_UNMAPPED_READ:
        s_sink = *(volatile uint32_t *)s_unmapped;
        break;
    case BM_FI_THUMB_CLEAR: {
        void (*fn)(void) = (void (*)(void))((uintptr_t)&target_fn & ~(uintptr_t)1U);
        fn();
        break;
    }
    case BM_FI_UNMAPPED_WRITE:
        *(volatile uint32_t *)s_unmapped = 0x12345678UL;
        bm_dsb();
        break;
    case BM_FI_DIV_ZERO:
        s_sink = (uint32_t)(100 / s_zero);
        break;
    case BM_FI_UNALIGNED:
        s_sink = *(volatile uint32_t *)(((uintptr_t)&s_sink) | 1U);
        break;
    case BM_FI_UDF:
        __asm volatile("udf #0");
        break;
    case BM_FI_NOCP: {
        volatile float f = 1.5f;
        BM_CLR(BM_SCB->CPACR, BM_SCB_CPACR_CP10_CP11_FULL);
        bm_dsb();
        bm_isb();
        f = f * 2.0f;
        s_sink = (uint32_t)f;
        break;
    }
    case BM_FI_FPU_CONTEXT_FAULT: {
        /* An active FPU context makes the next exception stack an extended
         * frame (FI-FLT-05). */
        volatile float f = 3.25f;
        f = f * 1.5f;
        s_sink = (uint32_t)f;
        __asm volatile("udf #1");
        break;
    }
    case BM_FI_ASSERT_MAIN:
        BM_ASSERT(s_zero != 0);
        break;
    case BM_FI_ASSERT_ISR:
        bm_ignore(bm_nvic_enable(BM_IRQ_TIM7, BM_PRIO_TEST));
        bm_nvic_set_pending(BM_IRQ_TIM7);
        bm_dsb();
        bm_isb();
        break;
    case BM_FI_UNHANDLED_IRQ:
        /* CRYP does not exist on the F407 and has no handler: Default_Handler
         * reports the vector (FI-FLT-07). */
        bm_ignore(bm_nvic_enable(BM_IRQ_CRYP, BM_PRIO_TEST));
        bm_nvic_set_pending(BM_IRQ_CRYP);
        bm_dsb();
        bm_isb();
        break;
    case BM_FI_CORRUPT_MSP:
        __asm volatile("msr msp, %0\n\tudf #2" ::"r"(s_bad_stack) : "memory");
        break;
    case BM_FI_STACK_OVERFLOW:
        g_bm_fi_recursion_canary = 0xC0FFEE00UL;
        s_sink = recurse(0U);
        break;
    case BM_FI_EXEC_SRAM: {
        s_ram_code[0] = 0x4770U; /* bx lr */
        bm_dsb();
        bm_isb();
        void (*fn)(void) = (void (*)(void))(((uintptr_t)s_ram_code) | 1U);
        fn();
        break;
    }
    case BM_FI_NULL_STRUCT: {
        const four_words_t *p = (const four_words_t *)s_null;
        s_sink = ((const volatile four_words_t *)p)->d; /* MMFAR 0xC */
        break;
    }
    case BM_FI_HANG:
        for (;;) {
            s_sink++;
        }
    default:
        break;
    }
}
