/*
 * switch.S - Cortex-M4F context switch (spec 6.1).
 *
 * Written from the ARMv7-M Architecture Reference Manual (DDI 0403E):
 * B1.5.6 exception entry, B1.5.7 stack frames, B1.5.8 exception return and
 * EXC_RETURN; and from Arm AN298 (Cortex-M4(F) lazy stacking).
 *
 * Frame saved by software on the task's PSP, lowest address first:
 *   r4 r5 r6 r7 r8 r9 r10 r11 EXC_RETURN   (9 words, always)
 *   s16 .. s31                             (16 words, only for FP frames)
 * Above it the hardware frame: r0-r3 r12 lr pc xpsr (8 words), plus
 * s0-s15 FPSCR and a reserved word (18 more) when EXC_RETURN bit 4 is 0.
 *
 * tk_sw_stamp[0] and [1] receive the cycle counter at entry and just before
 * the return, for the switch-time statistics (TK-MEAS-02). tk_cyc_src points
 * at the counter register the board chose (DWT CYCCNT on the STM32).
 */
    .syntax unified
    .cpu cortex-m4
    .fpu fpv4-sp-d16
    .thumb

    .equ TK_BASEPRI_MAX_VAL, 0x50

    .text

/* ------------------------------------------------------------------ PendSV */
    .global PendSV_Handler
    .type   PendSV_Handler, %function
    .thumb_func
PendSV_Handler:
    ldr     r1, =tk_cyc_src          @ r1 = &tk_cyc_src
    ldr     r1, [r1]                 @ r1 = counter register address
    ldr     r2, [r1]                 @ r2 = counter now
    ldr     r3, =tk_sw_stamp
    str     r2, [r3]                 @ tk_sw_stamp[0] = entry time

    mrs     r0, psp                  @ r0 = outgoing task's stack pointer
    isb
    tst     lr, #0x10                @ EXC_RETURN bit 4 == 0: extended FP frame
    it      eq
    vstmdbeq r0!, {s16-s31}          @ FP instruction: completes any pending lazy save first
    stmdb   r0!, {r4-r11, lr}        @ callee-saved registers and this task's EXC_RETURN
    ldr     r1, =tk_current
    ldr     r2, [r1]                 @ r2 = tk_current
    str     r0, [r2]                 @ tcb->sp (offset 0)

tk_restore_next:
    mov     r3, #TK_BASEPRI_MAX_VAL
    msr     basepri, r3              @ mask kernel-aware ISRs around the decision only
    dsb
    isb
    bl      tk_switch                @ picks next, sets tk_current, MPU guard, trace pins
    mov     r3, #0
    msr     basepri, r3
    isb

    ldr     r1, =tk_current
    ldr     r2, [r1]
    ldr     r0, [r2]                 @ r0 = incoming task's saved SP
    ldmia   r0!, {r4-r11, lr}        @ restore registers and its EXC_RETURN
    tst     lr, #0x10
    it      eq
    vldmiaeq r0!, {s16-s31}          @ FP task: restore the high FP registers
    msr     psp, r0
    isb

    ldr     r1, =tk_cyc_src
    ldr     r1, [r1]
    ldr     r2, [r1]
    ldr     r3, =tk_sw_stamp
    str     r2, [r3, #4]             @ tk_sw_stamp[1] = exit time
    dsb                              @ Arm erratum 838869 workaround: DSB before return
    bx      lr                       @ hardware unstacks the rest from the PSP
    .size   PendSV_Handler, .-PendSV_Handler

/* -------------------------------------------------------------------- SVC */
/* Started once, by svc 0 in tk_port_start_asm: load the first task's frame
 * built by tk_port_stack_init and return to it in Thread mode on the PSP. */
    .global SVC_Handler
    .type   SVC_Handler, %function
    .thumb_func
SVC_Handler:
    ldr     r1, =tk_current
    ldr     r2, [r1]
    ldr     r0, [r2]                 @ first task's saved SP
    ldmia   r0!, {r4-r11, lr}        @ lr = 0xFFFFFFFD from the fabricated frame
    msr     psp, r0
    isb
    mov     r0, #0
    msr     basepri, r0
    dsb
    bx      lr                       @ Thread mode, PSP, basic frame
    .size   SVC_Handler, .-SVC_Handler

/* ---------------------------------------------------- first task start */
/* tk_port_start_asm(): reset the MSP to its initial value from the vector
 * table (the startup stack is reclaimed for handlers, TK-CTX-03), enable
 * interrupts and take SVC 0. Never returns. */
    .global tk_port_start_asm
    .type   tk_port_start_asm, %function
    .thumb_func
tk_port_start_asm:
    ldr     r0, =0xE000ED08          @ VTOR
    ldr     r0, [r0]
    ldr     r0, [r0]                 @ vector[0] = initial MSP
    msr     msp, r0
    mov     r0, #0
    msr     control, r0              @ privileged, MSP in Thread mode until the SVC returns
    isb
    mov     r0, #TK_BASEPRI_MAX_VAL  @ keep SysTick and PendSV masked until the SVC
    msr     basepri, r0              @ handler has a valid PSP (it clears BASEPRI);
    isb                              @ SVCall at priority 0 is not masked
    cpsie   i
    cpsie   f
    dsb
    isb
    svc     0
    b       .                        @ not reached
    .size   tk_port_start_asm, .-tk_port_start_asm

/* ------------------------------------------------------------- MemManage */
/* A guard hit in a task (EXC_RETURN bit 2 = 1, Thread mode on the PSP): the
 * C part marks the task dead and discards its lazy FP state; then the
 * PendSV tail restores the next task directly from this handler. The dead
 * task's frame is never saved, so a stacking fault (MSTKERR) needs no valid
 * frame. A fault from Handler mode is fatal. */
    .global MemManage_Handler
    .type   MemManage_Handler, %function
    .thumb_func
MemManage_Handler:
    tst     lr, #0x4                 @ EXC_RETURN bit 2: 1 = came from the PSP
    beq     1f
    mov     r0, lr
    bl      tk_port_memfault_task    @ returns only if a task was killed
    b       tk_restore_next
1:  mov     r0, lr
    bl      tk_port_memfault_handler @ does not return
    b       .
    .size   MemManage_Handler, .-MemManage_Handler

    .ltorg
