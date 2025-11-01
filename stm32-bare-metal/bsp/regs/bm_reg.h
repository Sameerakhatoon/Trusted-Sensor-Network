/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Register access layer.
 *
 * Every driver touches hardware only through these macros. On the target they
 * compile to a plain volatile load or store. In the host test build (BM_HOST)
 * they call bm_reg_read() and bm_reg_write() in tests/host/fake/regs_fake.c,
 * which keep each peripheral in a RAM block, record every write in order and
 * let a test simulate hardware reactions (a ready flag that follows an enable
 * bit, a busy flag that clears after a few polls).
 *
 * Only 32-bit accesses are used. RM0090 allows word access to every register
 * this repo touches (NVIC priority bytes are updated with read-modify-write of
 * the containing word).
 */
#ifndef BM_REG_H
#define BM_REG_H

#include <stdint.h>

#if defined(BM_HOST) && BM_HOST

uint32_t bm_reg_read(const volatile uint32_t *reg);
void bm_reg_write(volatile uint32_t *reg, uint32_t value);
void *bm_fake_periph(uintptr_t base, uint32_t size);

#define BM_PERIPH(type, base) ((type *)bm_fake_periph((uintptr_t)(base), (uint32_t)sizeof(type)))

#else

/* always_inline: these are used inside .ramfunc code that must not call
 * into flash while an erase stalls it (BM-FLASH-07). */
__attribute__((always_inline)) static inline uint32_t bm_reg_read(const volatile uint32_t *reg)
{
    return *reg;
}

__attribute__((always_inline)) static inline void bm_reg_write(volatile uint32_t *reg, uint32_t value)
{
    *reg = value;
}

#define BM_PERIPH(type, base) ((type *)(uintptr_t)(base))

#endif

#define BM_RD(reg)                        bm_reg_read(&(reg))
#define BM_WR(reg, value)                 bm_reg_write(&(reg), (uint32_t)(value))
#define BM_SET(reg, mask)                 BM_WR((reg), BM_RD(reg) | (uint32_t)(mask))
#define BM_CLR(reg, mask)                 BM_WR((reg), BM_RD(reg) & ~(uint32_t)(mask))
#define BM_MOD(reg, clear_mask, set_mask) BM_WR((reg), (BM_RD(reg) & ~(uint32_t)(clear_mask)) | (uint32_t)(set_mask))

/* Field helpers: BM_FIELD(value, pos) places value at bit pos. */
#define BM_BIT(n)                          (1UL << (n))
#define BM_FIELD(value, pos)               ((uint32_t)(value) << (pos))
#define BM_GETFIELD(reg_value, pos, width) (((reg_value) >> (pos)) & ((1UL << (width)) - 1UL))

#endif /* BM_REG_H */
