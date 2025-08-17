/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_mpu.h"

#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_regs.h"

#if !(defined(BM_HOST) && BM_HOST)
extern uint32_t __ramfunc_start;
extern uint32_t __stack_guard;
#endif

uint32_t bm_mpu_size_field(uint32_t size)
{
    uint32_t n = 0U;
    while ((n < 32U) && ((1UL << n) < size)) {
        n++;
    }
    return n - 1U;
}

bm_err_t bm_mpu_encode(uint8_t region, uint32_t base, uint32_t size, uint8_t ap, bool xn, bm_mpu_mem_t mem,
                       bool shareable, bm_mpu_region_t *out)
{
    if ((out == NULL) || (region > 7U) || (size < 32U) || ((size & (size - 1U)) != 0U) ||
        ((base & (size - 1U)) != 0U) || (ap > 7U)) {
        return BM_ERR_BADARG;
    }
    uint32_t attr;
    switch (mem) {
    case BM_MPU_MEM_NORMAL_WT:
        attr = BM_MPU_RASR_C;
        break;
    case BM_MPU_MEM_NORMAL_WB:
        attr = BM_MPU_RASR_C | BM_MPU_RASR_B;
        break;
    case BM_MPU_MEM_DEVICE:
        attr = BM_MPU_RASR_B;
        break;
    default:
        attr = 0U;
        break;
    }
    if (shareable) {
        attr |= BM_MPU_RASR_S;
    }
    out->rbar = (base & 0xFFFFFFE0UL) | BM_MPU_RBAR_VALID | region;
    out->rasr = BM_FIELD(ap, BM_MPU_RASR_AP_Pos) | (xn ? BM_MPU_RASR_XN : 0U) | attr |
                BM_FIELD(bm_mpu_size_field(size), BM_MPU_RASR_SIZE_Pos) | BM_MPU_RASR_ENABLE;
    return BM_OK;
}

static void write_region(const bm_mpu_region_t *r)
{
    BM_WR(BM_MPU->RBAR, r->rbar); /* VALID set: RBAR also selects the region */
    BM_WR(BM_MPU->RASR, r->rasr);
}

bm_err_t bm_mpu_init(const bm_mpu_layout_t *layout)
{
    bm_mpu_layout_t l;
    if (layout != NULL) {
        l = *layout;
    } else {
#if defined(BM_HOST) && BM_HOST
        return BM_ERR_BADARG;
#else
        l.ramfunc_base = (uint32_t)(uintptr_t)&__ramfunc_start;
        l.guard_base = (uint32_t)(uintptr_t)&__stack_guard;
#endif
    }
    bm_mpu_region_t r[7];
    bm_err_t err = BM_OK;
    err = (err == BM_OK) ? bm_mpu_encode(BM_MPU_REGION_FLASH, BM_FLASH_BASE_ADDR, BM_FLASH_SIZE, BM_MPU_AP_RO, false,
                                         BM_MPU_MEM_NORMAL_WT, false, &r[0])
                         : err;
    err = (err == BM_OK) ? bm_mpu_encode(BM_MPU_REGION_SRAM, BM_SRAM1_BASE_ADDR, 0x20000UL, BM_MPU_AP_FULL, true,
                                         BM_MPU_MEM_NORMAL_WB, true, &r[1])
                         : err;
    err = (err == BM_OK) ? bm_mpu_encode(BM_MPU_REGION_CCM, BM_CCM_BASE_ADDR, BM_CCM_SIZE, BM_MPU_AP_FULL, true,
                                         BM_MPU_MEM_NORMAL_WB, false, &r[2])
                         : err;
    err = (err == BM_OK) ? bm_mpu_encode(BM_MPU_REGION_PERIPH, 0x40000000UL, 0x20000000UL, BM_MPU_AP_PRIV_RW, true,
                                         BM_MPU_MEM_DEVICE, true, &r[3])
                         : err;
    err = (err == BM_OK) ? bm_mpu_encode(BM_MPU_REGION_RAMFUNC, l.ramfunc_base, 1024U, BM_MPU_AP_RO, false,
                                         BM_MPU_MEM_NORMAL_WB, true, &r[4])
                         : err;
    err = (err == BM_OK) ? bm_mpu_encode(BM_MPU_REGION_NULL, 0U, 1024U, BM_MPU_AP_NONE, true, BM_MPU_MEM_STRONG,
                                         false, &r[5])
                         : err;
    err = (err == BM_OK) ? bm_mpu_encode(BM_MPU_REGION_GUARD, l.guard_base, 256U, BM_MPU_AP_NONE, true,
                                         BM_MPU_MEM_NORMAL_WB, false, &r[6])
                         : err;
    if (err != BM_OK) {
        return err;
    }
    bm_dmb();
    BM_WR(BM_MPU->CTRL, 0U);
    for (uint32_t i = 0U; i < 7U; i++) {
        write_region(&r[i]);
    }
    /* Region 4 unused: disable it explicitly. */
    BM_WR(BM_MPU->RNR, 4U);
    BM_WR(BM_MPU->RASR, 0U);
    BM_WR(BM_MPU->CTRL, BM_MPU_CTRL_PRIVDEFENA | BM_MPU_CTRL_ENABLE); /* HFNMIENA = 0 */
    BM_SET(BM_SCB->SHCSR, BM_SCB_SHCSR_MEMFAULTENA);
    bm_dsb();
    bm_isb();
    return BM_OK;
}

void bm_mpu_disable(void)
{
    bm_dmb();
    BM_WR(BM_MPU->CTRL, 0U);
    bm_dsb();
    bm_isb();
}

bool bm_mpu_enabled(void)
{
    return (BM_RD(BM_MPU->CTRL) & BM_MPU_CTRL_ENABLE) != 0U;
}

bm_err_t bm_mpu_set_guard(uint8_t region, uint32_t base, uint32_t size)
{
    bm_mpu_region_t r;
    const bm_err_t err = bm_mpu_encode(region, base, size, BM_MPU_AP_NONE, true, BM_MPU_MEM_NORMAL_WB, false, &r);
    if (err != BM_OK) {
        return err;
    }
    write_region(&r);
    bm_dsb();
    bm_isb();
    return BM_OK;
}

void bm_mpu_flash_writable(bool writable)
{
    if (!bm_mpu_enabled()) {
        return;
    }
    BM_WR(BM_MPU->RNR, BM_MPU_REGION_FLASH);
    BM_MOD(BM_MPU->RASR, BM_FIELD(7U, BM_MPU_RASR_AP_Pos),
           BM_FIELD(writable ? BM_MPU_AP_PRIV_RW : BM_MPU_AP_RO, BM_MPU_RASR_AP_Pos));
    bm_dsb();
    bm_isb();
}

void bm_mpu_read_region(uint8_t region, bm_mpu_region_t *out)
{
    BM_WR(BM_MPU->RNR, region & 7U);
    out->rbar = BM_RD(BM_MPU->RBAR);
    out->rasr = BM_RD(BM_MPU->RASR);
}
