/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The jump (SB-HO-03, SB-HO-05): set VTOR, scrub the bootloader's RAM
 * (SRAM1 0x20000000 to 0x20007FFF and the CCM, where its stack lives) but
 * never the boot share at 0x2001F800, load MSP, clear CONTROL (privileged,
 * MSP, FPCA 0) and branch to the reset vector. Written as a naked function
 * that uses registers only, because the compiler must not touch the stack
 * once it has been scrubbed or once MSP has changed.
 */
#include "handoff.h"

__attribute__((naked, noreturn)) void handoff_jump(const handoff_target_t *t
                                                   __attribute__((unused)))
{
    __asm volatile("cpsid i                \n"
                   "ldr   r4, [r0, #0]     \n" /* vtor */
                   "ldr   r5, [r0, #4]     \n" /* initial MSP */
                   "ldr   r6, [r0, #8]     \n" /* reset vector */
                   "ldr   r1, =0xE000ED08  \n"
                   "str   r4, [r1]         \n" /* SCB->VTOR */
                   "movs  r2, #0           \n"
                   "ldr   r1, =0x20000000  \n"
                   "ldr   r3, =0x20008000  \n"
                   "1: str r2, [r1], #4    \n"
                   "cmp   r1, r3           \n"
                   "blo   1b               \n"
                   "ldr   r1, =0x10000000  \n"
                   "ldr   r3, =0x10010000  \n"
                   "2: str r2, [r1], #4    \n"
                   "cmp   r1, r3           \n"
                   "blo   2b               \n"
                   "msr   msp, r5          \n"
                   "msr   control, r2      \n"
                   "isb                    \n"
                   "dsb                    \n"
                   "cpsie i                \n"
                   "bx    r6               \n"
                   ".ltorg                 \n");
}
