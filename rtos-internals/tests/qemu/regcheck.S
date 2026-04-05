/*
 * regcheck.S - load known values into registers, spin so that interrupts and
 * context switches land in the middle, then store what the registers hold.
 * The C side compares; any difference is a context switch bug (TK-CTX-07).
 */
    .syntax unified
    .cpu cortex-m4
    .fpu fpv4-sp-d16
    .thumb
    .text

/* void reg_check(const uint32_t pat[14], uint32_t out[15], uint32_t spin)
 * pat[0..11] -> r1..r12, pat[12] -> lr, pat[13] -> APSR (N Z C V Q).
 * out[0..12] = r1..r12, lr after the spin; out[13] = APSR; out[14] = r0
 * (the spin counter, must be 0). The spin loop uses only instructions that
 * leave the flags alone (cbz, sub.w without S, b). */
    .global reg_check
    .type   reg_check, %function
    .thumb_func
reg_check:
    push    {r4-r11, lr}
    sub     sp, #8
    str     r1, [sp]                 @ out pointer
    mov     lr, r0                   @ pattern pointer
    mov     r0, r2                   @ spin count
    ldr     r1, [lr, #52]
    msr     APSR_nzcvq, r1           @ flags pattern
    ldmia   lr, {r1-r12, lr}         @ every other register from the pattern
1:  cbz     r0, 2f
    sub.w   r0, r0, #1
    b       1b
2:  push    {r1-r12, lr}             @ 13 words
    mrs     r1, APSR
    ldr     r2, [sp, #52]            @ out pointer
    str     r1, [r2, #52]
    str     r0, [r2, #56]
    ldmia   sp!, {r3-r9}             @ copy the 13 saved words to out[0..12]
    stmia   r2!, {r3-r9}
    ldmia   sp!, {r3-r8}
    stmia   r2!, {r3-r8}
    add     sp, #8
    pop     {r4-r11, pc}
    .size   reg_check, .-reg_check

/* void fp_check(const uint32_t pat[33], uint32_t out[33], uint32_t spin)
 * pat[0..31] -> s0..s31, pat[32] -> FPSCR; out the same after the spin.
 * s16..s31 are callee-saved under the AAPCS, so they are pushed first: the
 * first version did not, and when the timer ISR called it, it corrupted the
 * high FP registers of the task it interrupted (a test bug, not a kernel
 * bug; the ISR is compiled code and must follow the AAPCS). */
    .global fp_check
    .type   fp_check, %function
    .thumb_func
fp_check:
    vpush   {s16-s31}
    vldmia  r0, {s0-s31}
    ldr     r3, [r0, #128]
    vmsr    fpscr, r3
1:  cbz     r2, 2f
    sub.w   r2, r2, #1
    b       1b
2:  vstmia  r1, {s0-s31}
    vmrs    r3, fpscr
    str     r3, [r1, #128]
    vpop    {s16-s31}
    bx      lr
    .size   fp_check, .-fp_check
