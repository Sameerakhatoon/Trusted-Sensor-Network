/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BM_FAULT_INJECT_H
#define BM_FAULT_INJECT_H

#include <stdint.h>

/* FAULT_INJECT kinds (protocol type 0x20). Values are part of the protocol:
 * tools/bmtool/bmtool/protocol.py mirrors them. */
typedef enum {
    BM_FI_NULL_READ = 1,         /* FI-FLT-01: MemManage DACCVIOL, MMFAR 0 (MPU on) */
    BM_FI_UNMAPPED_READ = 2,     /* FI-FLT-01: BusFault PRECISERR, BFAR */
    BM_FI_THUMB_CLEAR = 3,       /* FI-FLT-02: UsageFault INVSTATE */
    BM_FI_UNMAPPED_WRITE = 4,    /* FI-FLT-03: IMPRECISERR, or PRECISERR with DISDEFWBUF */
    BM_FI_DIV_ZERO = 5,          /* FI-FLT-04: DIVBYZERO */
    BM_FI_UNALIGNED = 6,         /* FI-FLT-04: UNALIGNED (debug build) */
    BM_FI_UDF = 7,               /* FI-FLT-04: UNDEFINSTR */
    BM_FI_NOCP = 8,              /* FI-FLT-05: NOCP */
    BM_FI_FPU_CONTEXT_FAULT = 9, /* FI-FLT-05: extended frame decoded */
    BM_FI_ASSERT_MAIN = 10,      /* FI-FLT-06 */
    BM_FI_ASSERT_ISR = 11,       /* FI-FLT-06 */
    BM_FI_UNHANDLED_IRQ = 12,    /* FI-FLT-07 */
    BM_FI_CORRUPT_MSP = 13,      /* FI-FLT-08 */
    BM_FI_STACK_OVERFLOW = 14,   /* FI-MPU-01 */
    BM_FI_EXEC_SRAM = 15,        /* FI-MPU-02 */
    BM_FI_NULL_STRUCT = 16,      /* FI-MPU-03 */
    BM_FI_HANG = 17,             /* FI-WDG-02 (with the WWDG running), FI-WDG-01 */
} bm_fi_kind_t;

void bm_fi_inject(bm_fi_kind_t kind);
extern volatile uint32_t g_bm_fi_recursion_canary;

#endif /* BM_FAULT_INJECT_H */
