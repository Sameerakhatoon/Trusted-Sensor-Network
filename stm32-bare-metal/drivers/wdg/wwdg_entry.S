/* SPDX-License-Identifier: Apache-2.0 */
/*
 * WWDG early wake-up entry. The handler needs the stacked frame of the code
 * it interrupted, to record where the main loop was stuck (BM-WDG-06), so it
 * selects MSP or PSP from EXC_RETURN bit 2 like the fault stubs, then calls
 * bm_wwdg_isr(frame, exc_return) and returns normally.
 */
        .syntax unified
        .cpu cortex-m4
        .thumb
        .text
        .global WWDG_IRQHandler
        .type WWDG_IRQHandler, %function
        .thumb_func
WWDG_IRQHandler:
        tst     lr, #4
        ite     eq
        mrseq   r0, msp
        mrsne   r0, psp
        mov     r1, lr
        push    {r4, lr}
        bl      bm_wwdg_isr
        dsb
        pop     {r4, pc}
        .size WWDG_IRQHandler, . - WWDG_IRQHandler
