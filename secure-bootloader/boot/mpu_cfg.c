/* SPDX-License-Identifier: Apache-2.0 */
#include "mpu_cfg.h"

#include <string.h>

#include "tsn_layout.h"

static const mpu_region_t k_regions[MPU_REGIONS - 1u] = {
    {TSN_FLASH_BASE, TSN_FLASH_SIZE, MPU_AP_RW, true, false},  /* 0 flash: data only */
    {TSN_BL_BASE, TSN_BL_SIZE, MPU_AP_PRO, false, false},      /* 1 bootloader: RX */
    {0x10000000u, 0x00010000u, MPU_AP_RW, true, false},        /* 2 CCM (stack): RW XN */
    {TSN_SRAM_BASE, 0x00020000u, MPU_AP_RW, true, false},      /* 3 SRAM1+2: RW XN */
    {0x40000000u, 0x20000000u, MPU_AP_RW, true, true},         /* 4 peripherals: XN */
    {0x1FFF0000u, 0x00010000u, MPU_AP_RW, true, false},        /* 5 system memory, OTP: XN */
};

uint32_t mpu_cfg_table(mpu_region_t out[MPU_REGIONS], uint32_t stack_bottom)
{
    (void)memcpy(out, k_regions, sizeof(k_regions));
    /* 6: 32-byte no-access guard at the bottom of the stack (SB-MPU-02) */
    out[MPU_REGIONS - 1u].base = stack_bottom & ~31u;
    out[MPU_REGIONS - 1u].size = 32u;
    out[MPU_REGIONS - 1u].ap = MPU_AP_NONE;
    out[MPU_REGIONS - 1u].xn = true;
    out[MPU_REGIONS - 1u].device = false;
    return MPU_REGIONS;
}

static uint32_t size_field(uint32_t size)
{
    uint32_t n = 0u;
    while ((1u << (n + 1u)) < size) {
        n++;
    }
    return n; /* region size = 2^(n + 1) */
}

bool mpu_region_valid(const mpu_region_t *r)
{
    bool pow2 = (r->size >= 32u) && ((r->size & (r->size - 1u)) == 0u);
    return pow2 && ((r->base & (r->size - 1u)) == 0u); /* base aligned to its size */
}

uint32_t mpu_rasr(const mpu_region_t *r)
{
    /* TEX/S/C/B: normal memory write-back (TEX 0, C 1, B 1), or device
     * (TEX 0, C 0, B 1) for peripherals; ARMv7-M ARM table B3-13. */
    uint32_t attr = r->device ? (1u << 16) : ((1u << 17) | (1u << 16));
    return (r->xn ? (1u << 28) : 0u) | ((uint32_t)r->ap << 24) | attr | (size_field(r->size) << 1) |
           1u;
}

#if defined(__arm__)
#define MPU_CTRL (*(volatile uint32_t *)0xE000ED94u)
#define MPU_RNR (*(volatile uint32_t *)0xE000ED98u)
#define MPU_RBAR (*(volatile uint32_t *)0xE000ED9Cu)
#define MPU_RASR (*(volatile uint32_t *)0xE000EDA0u)
#define SCB_SHCSR (*(volatile uint32_t *)0xE000ED24u)

void mpu_cfg_apply(uint32_t stack_bottom)
{
    mpu_region_t t[MPU_REGIONS];
    uint32_t n = mpu_cfg_table(t, stack_bottom);
    MPU_CTRL = 0u;
    for (uint32_t i = 0u; i < n; i++) {
        MPU_RNR = i;
        MPU_RBAR = t[i].base;
        MPU_RASR = mpu_rasr(&t[i]);
    }
    SCB_SHCSR |= (1u << 16);  /* MemManage fault enable */
    MPU_CTRL = 5u;            /* ENABLE | PRIVDEFENA: background map privileged only */
    __asm volatile("dsb\n isb" ::: "memory");
}

void mpu_cfg_disable(void)
{
    __asm volatile("dsb" ::: "memory");
    MPU_CTRL = 0u; /* SB-HO-04: the application configures its own */
    __asm volatile("dsb\n isb" ::: "memory");
}
#endif
