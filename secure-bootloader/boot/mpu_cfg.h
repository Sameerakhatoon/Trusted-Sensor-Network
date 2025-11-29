/* SPDX-License-Identifier: Apache-2.0 */
/*
 * MPU regions while the bootloader runs (spec s6.17, SB-MPU-01), ARMv7-M
 * PMSAv7: a higher region number wins where regions overlap. A parser bug
 * in ISO-TP, COBS, UDS or TLV code cannot execute injected bytes from RAM
 * and cannot silently run off the stack.
 *
 * Deviation from the spec text, forced by flash programming: flash
 * outside S0/S1 is read-write (not read-only) and execute-never, because
 * programming the slots and the metadata writes to flash addresses; S0/S1
 * are read-only and executable. The bootloader has no RAM functions
 * (hal_flash.c busy-waits from flash; ADR-13), so all of SRAM is
 * execute-never. Found in Renode: an earlier table kept repo 1's 1 KB
 * .ramfunc block read-only at 0x20000000, where .data now starts, and every
 * boot ended in a MemManage fault at 0x20000014.
 */
#ifndef TSN_MPU_CFG_H
#define TSN_MPU_CFG_H

#include <stdbool.h>
#include <stdint.h>

#define MPU_AP_NONE   0u
#define MPU_AP_RW     3u
#define MPU_AP_PRO    5u /* privileged read-only */

typedef struct {
    uint32_t base;
    uint32_t size;   /* power of two, at least 32 */
    uint8_t ap;
    bool xn;
    bool device;
} mpu_region_t;

#define MPU_REGIONS 7u

/* Fill the bootloader's table; stack_bottom is the lowest stack address
 * (the 32-byte no-access guard sits there). Returns the region count. */
uint32_t mpu_cfg_table(mpu_region_t out[MPU_REGIONS], uint32_t stack_bottom);
/* RBAR/RASR encodings (pure, UT-41). */
uint32_t mpu_rasr(const mpu_region_t *r);
bool mpu_region_valid(const mpu_region_t *r);

#if defined(__arm__)
void mpu_cfg_apply(uint32_t stack_bottom);
void mpu_cfg_disable(void);
#endif

#endif /* TSN_MPU_CFG_H */
