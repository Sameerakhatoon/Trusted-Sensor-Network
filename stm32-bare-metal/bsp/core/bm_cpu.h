/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Core intrinsics: barriers, interrupt masking and special registers
 * (ARMv7-M ARM, MRS/MSR, CPSID/CPSIE, DSB/ISB). The host test build replaces
 * them with functions in tests/host/fake/cpu_fake.c that record the calls and
 * keep BASEPRI and PRIMASK in variables.
 */
#ifndef BM_CPU_H
#define BM_CPU_H

#include <stdbool.h>
#include <stdint.h>

/* CONTROL.FPCA: an FPU context is active, so the next exception reserves
 * the extended frame for lazy stacking (ARMv7-M CONTROL register). */
#define BM_CONTROL_FPCA (1UL << 2)

#if defined(BM_HOST) && BM_HOST

void bm_dsb(void);
void bm_isb(void);
void bm_dmb(void);
void bm_irq_disable(void);
void bm_irq_enable(void);
uint32_t bm_get_primask(void);
void bm_set_primask(uint32_t v);
uint32_t bm_get_basepri(void);
void bm_set_basepri(uint32_t v);
uint32_t bm_get_msp(void);
uint32_t bm_get_psp(void);
uint32_t bm_get_control(void);
void bm_set_control(uint32_t v);
void bm_wfi(void);
void bm_nop(void);
void bm_bkpt(void);
uint32_t bm_get_pc(void);

#else

static inline void bm_dsb(void)
{
    __asm volatile("dsb 0xF" ::: "memory");
}

static inline void bm_isb(void)
{
    __asm volatile("isb 0xF" ::: "memory");
}

static inline void bm_dmb(void)
{
    __asm volatile("dmb 0xF" ::: "memory");
}

static inline void bm_irq_disable(void)
{
    __asm volatile("cpsid i" ::: "memory");
}

static inline void bm_irq_enable(void)
{
    __asm volatile("cpsie i" ::: "memory");
}

static inline uint32_t bm_get_primask(void)
{
    uint32_t v;
    __asm volatile("mrs %0, primask" : "=r"(v));
    return v;
}

static inline void bm_set_primask(uint32_t v)
{
    __asm volatile("msr primask, %0" ::"r"(v) : "memory");
}

static inline uint32_t bm_get_basepri(void)
{
    uint32_t v;
    __asm volatile("mrs %0, basepri" : "=r"(v));
    return v;
}

static inline void bm_set_basepri(uint32_t v)
{
    __asm volatile("msr basepri, %0" ::"r"(v) : "memory");
}

static inline uint32_t bm_get_msp(void)
{
    uint32_t v;
    __asm volatile("mrs %0, msp" : "=r"(v));
    return v;
}

static inline uint32_t bm_get_psp(void)
{
    uint32_t v;
    __asm volatile("mrs %0, psp" : "=r"(v));
    return v;
}

static inline uint32_t bm_get_control(void)
{
    uint32_t v;
    __asm volatile("mrs %0, control" : "=r"(v));
    return v;
}

/* MSR CONTROL followed by the ISB the architecture requires. */
static inline void bm_set_control(uint32_t v)
{
    __asm volatile("msr control, %0\n\tisb 0xF" ::"r"(v) : "memory");
}

static inline void bm_wfi(void)
{
    __asm volatile("wfi" ::: "memory");
}

static inline void bm_nop(void)
{
    __asm volatile("nop");
}

static inline void bm_bkpt(void)
{
    __asm volatile("bkpt #0");
}

static inline uint32_t bm_get_pc(void)
{
    uint32_t v;
    __asm volatile("mov %0, pc" : "=r"(v));
    return v;
}

#endif

#endif /* BM_CPU_H */
