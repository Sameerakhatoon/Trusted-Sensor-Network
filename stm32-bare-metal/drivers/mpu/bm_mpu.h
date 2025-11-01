/* SPDX-License-Identifier: Apache-2.0 */
/*
 * MPU configuration (section 6.24, ARMv7-M PMSAv7: 8 regions, each a power
 * of two from 32 bytes, base aligned to its size; on overlap the highest
 * region number wins).
 *
 *   0  0x08000000  1 MB    read-only, executable     flash (priv RW while programming)
 *   1  0x20000000  128 KB  read/write, XN            SRAM1 and SRAM2
 *   2  0x10000000  64 KB   read/write, XN            CCM
 *   3  0x40000000  512 MB  privileged RW, XN, device peripherals and backup SRAM
 *   4  (unused: the system region is always XN in the default map)
 *   5  .ramfunc    1 KB    read-only, executable     RAM functions
 *   6  0x00000000  1 KB    no access, XN             NULL guard (flash boot alias)
 *   7  guard       256 B   no access, XN             main stack guard
 *
 * PRIVDEFENA = 1 keeps the default map for everything else (system memory
 * with the calibration values, the PPB). HFNMIENA = 0: HardFault and NMI run
 * with the MPU off, which is why the stack guard is 256 bytes (section 6.3).
 */
#ifndef BM_MPU_H
#define BM_MPU_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_MPU_REGION_FLASH   0U
#define BM_MPU_REGION_SRAM    1U
#define BM_MPU_REGION_CCM     2U
#define BM_MPU_REGION_PERIPH  3U
#define BM_MPU_REGION_RAMFUNC 5U
#define BM_MPU_REGION_NULL    6U
#define BM_MPU_REGION_GUARD   7U

/* Access permission field values (ARMv7-M ARM, MPU_RASR.AP). */
#define BM_MPU_AP_NONE    0U /* no access */
#define BM_MPU_AP_PRIV_RW 1U /* privileged read/write */
#define BM_MPU_AP_FULL    3U /* read/write for both */
#define BM_MPU_AP_PRIV_RO 5U /* privileged read-only */
#define BM_MPU_AP_RO      6U /* read-only for both */

typedef enum {
    BM_MPU_MEM_NORMAL_WT = 0, /* TEX 000 C 1 B 0: flash */
    BM_MPU_MEM_NORMAL_WB,     /* TEX 000 C 1 B 1: SRAM, CCM */
    BM_MPU_MEM_DEVICE,        /* TEX 000 C 0 B 1, shareable: peripherals */
    BM_MPU_MEM_STRONG,        /* TEX 000 C 0 B 0: strongly ordered */
} bm_mpu_mem_t;

typedef struct {
    uint32_t rbar;
    uint32_t rasr;
} bm_mpu_region_t;

/* Pure (UT-MPU-01): encode a region. BM_ERR_BADARG for a size that is not a
 * power of two of at least 32 bytes, or a base not aligned to it. */
bm_err_t bm_mpu_encode(uint8_t region, uint32_t base, uint32_t size, uint8_t ap, bool xn, bm_mpu_mem_t mem,
                       bool shareable, bm_mpu_region_t *out);
/* SIZE field: log2(size) - 1. */
uint32_t bm_mpu_size_field(uint32_t size);

typedef struct {
    uint32_t ramfunc_base; /* 1 KB aligned */
    uint32_t guard_base;   /* 256-byte aligned */
} bm_mpu_layout_t;

/* Program the table above and enable (BM-MPU-01). layout NULL: take the
 * bounds from the linker symbols. */
bm_err_t bm_mpu_init(const bm_mpu_layout_t *layout) BM_MUST_CHECK;
void bm_mpu_disable(void);
bool bm_mpu_enabled(void);
/* Repo 3: move the stack guard on a context switch (BM-MPU-06). */
bm_err_t bm_mpu_set_guard(uint8_t region, uint32_t base, uint32_t size) BM_MUST_CHECK;
/* The flash driver opens region 0 for writes while it programs. */
void bm_mpu_flash_writable(bool writable);
/* Read back a region (RN-MPU-01). */
void bm_mpu_read_region(uint8_t region, bm_mpu_region_t *out);

#endif /* BM_MPU_H */
