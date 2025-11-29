/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Handoff to the application (spec s6.4). handoff_check() is pure and
 * host-tested (UT-37); handoff_jump() is the target-only assembly tail.
 */
#ifndef TSN_HANDOFF_H
#define TSN_HANDOFF_H

#include <stdint.h>

typedef struct {
    uint32_t vtor;         /* slot base + 0x200 */
    uint32_t initial_msp;  /* word 0 of the vector table */
    uint32_t reset_vector; /* word 1, Thumb bit set */
} handoff_target_t;

#define HANDOFF_OK          0
#define HANDOFF_ERR_VTOR   (-1)
#define HANDOFF_ERR_MSP    (-2)
#define HANDOFF_ERR_RESET  (-3)

/* SB-HO-01: MSP in (0x20000000, 0x2001F800] or (0x10000000, 0x10010000],
 * 8-byte aligned; reset vector
 * inside [payload_lo, payload_hi) with bit 0 set; VTOR 512-byte aligned. */
int handoff_check(const handoff_target_t *t, uint32_t payload_lo, uint32_t payload_hi);

#if defined(__arm__)
_Noreturn void handoff_jump(const handoff_target_t *t);
#endif

#endif /* TSN_HANDOFF_H */
