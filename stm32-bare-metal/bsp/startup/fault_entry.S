/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Fault entry stubs (ADR-002, BM-FLT-01, BM-FLT-02).
 *
 * Each stub loads a reason code and branches to a common path that:
 *   1. selects the stacked frame from EXC_RETURN bit 2 (0: MSP, 1: PSP),
 *   2. checks the frame pointer is word aligned and that a full frame (32
 *      bytes, or 104 bytes for an extended FPU frame, EXC_RETURN bit 4 = 0)
 *      lies inside CCM or SRAM; if not, sets the FRAME_INVALID flag,
 *   3. switches MSP to the fault emergency stack before any C code runs, so a
 *      corrupted or overflowed stack is never pushed further,
 *   4. tail-calls bm_fault_c(frame, exc_return, reason | flags).
 *
 * This must be assembly: the compiler would push to the stack in the
 * prologue of a C function, before the stack has been validated.
 *
 * Reason codes match bm_crash_reason_t in services/diag/bm_crash.h.
 */
        .syntax unified
        .cpu cortex-m4
        .fpu fpv4-sp-d16
        .thumb

        .equ REASON_HARDFAULT,  1
        .equ REASON_MEMMANAGE,  2
        .equ REASON_BUSFAULT,   3
        .equ REASON_USAGEFAULT, 4
        .equ REASON_NMI,        5
        .equ REASON_UNHANDLED,  6
        .equ FLAG_FRAME_INVALID, 0x100

        .equ CCM_START,  0x10000000
        .equ CCM_END,    0x10010000
        .equ SRAM_START, 0x20000000
        .equ SRAM_END,   0x20020000

#include "bm_irq.h"

        .text

/* Weak aliases: every interrupt handler defaults to Default_Handler, so an
 * enabled interrupt without a handler is reported as "vector N had no
 * handler" rather than as a hang (BM-STA-01, FI-FLT-07). */
#define WEAK_DEFAULT(sym) .weak sym ; .thumb_set sym, Default_Handler ;
        WEAK_DEFAULT(SVC_Handler)
        WEAK_DEFAULT(DebugMon_Handler)
        WEAK_DEFAULT(PendSV_Handler)
        WEAK_DEFAULT(SysTick_Handler)
#define BM_WEAK_IRQ(n, name) WEAK_DEFAULT(name##_IRQHandler)
        BM_IRQ_LIST(BM_WEAK_IRQ)

        .macro FAULT_ENTRY name, reason
        .global \name
        .type \name, %function
        .thumb_func
\name:
        movs    r2, #\reason
        b       bm_fault_common
        .size \name, . - \name
        .endm

        FAULT_ENTRY HardFault_Handler,  REASON_HARDFAULT
        FAULT_ENTRY MemManage_Handler,  REASON_MEMMANAGE
        FAULT_ENTRY BusFault_Handler,   REASON_BUSFAULT
        FAULT_ENTRY UsageFault_Handler, REASON_USAGEFAULT
        FAULT_ENTRY Default_Handler,    REASON_UNHANDLED

/*
 * NMI: the clock security system raises NMI when the HSE fails (BM-CLK-05).
 * bm_nmi_hook() handles that case and returns nonzero; the stub then returns
 * from the exception with the original EXC_RETURN. Any other NMI is a fault.
 */
        .global NMI_Handler
        .type NMI_Handler, %function
        .thumb_func
NMI_Handler:
        push    {r4, lr}
        bl      bm_nmi_hook
        pop     {r4, lr}
        cbz     r0, 1f
        bx      lr
1:      movs    r2, #REASON_NMI
        b       bm_fault_common
        .size NMI_Handler, . - NMI_Handler

        .global bm_fault_common
        .type bm_fault_common, %function
        .thumb_func
bm_fault_common:
        mov     r1, lr                  /* EXC_RETURN */
        tst     r1, #4
        ite     eq
        mrseq   r0, msp
        mrsne   r0, psp
        movs    r3, #32                 /* basic frame: 8 words */
        tst     r1, #16
        it      eq
        moveq   r3, #104                /* extended frame: 26 words */
        tst     r0, #3
        bne     2f                      /* misaligned frame pointer */
        adds    r3, r0, r3              /* r3 = end of the frame */
        ldr     r12, =CCM_START
        cmp     r0, r12
        blo     1f
        ldr     r12, =CCM_END
        cmp     r3, r12
        bls     3f                      /* inside CCM */
1:      ldr     r12, =SRAM_START
        cmp     r0, r12
        blo     2f
        ldr     r12, =SRAM_END
        cmp     r3, r12
        bls     3f                      /* inside SRAM1 or SRAM2 */
2:      orr     r2, r2, #FLAG_FRAME_INVALID
3:      ldr     r12, =__fault_stack_top
        mov     sp, r12                 /* emergency stack, BM-FLT-02 */
        b       bm_fault_c
        .size bm_fault_common, . - bm_fault_common

        .ltorg
