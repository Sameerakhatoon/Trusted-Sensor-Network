/* SPDX-License-Identifier: Apache-2.0 */
#include <stddef.h>

#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "regs_fake.h"

uint32_t g_fake_basepri;
uint32_t g_fake_primask;
uint32_t g_fake_wfi_count;
uint32_t g_fake_bkpt_count;
uint32_t g_fake_dsb_count;
uint32_t g_fake_msp = 0x1000F000UL;
uint32_t g_fake_psp;
uint32_t g_fake_control;
void (*g_fake_wfi_hook)(void);
jmp_buf *g_fake_reset_jmp;
uint32_t g_fake_cyccnt_step = 168U;

void bm_fake_cpu_reset(void)
{
    g_fake_basepri = 0U;
    g_fake_primask = 0U;
    g_fake_wfi_count = 0U;
    g_fake_bkpt_count = 0U;
    g_fake_dsb_count = 0U;
    g_fake_msp = 0x1000F000UL;
    g_fake_psp = 0U;
    g_fake_control = 0U;
    g_fake_wfi_hook = NULL;
    g_fake_reset_jmp = NULL;
    g_fake_cyccnt_step = 168U;
}

void bm_dsb(void)
{
    g_fake_dsb_count++;
}

void bm_isb(void)
{
}

void bm_dmb(void)
{
}

void bm_irq_disable(void)
{
    g_fake_primask = 1U;
}

void bm_irq_enable(void)
{
    g_fake_primask = 0U;
}

uint32_t bm_get_primask(void)
{
    return g_fake_primask;
}

void bm_set_primask(uint32_t v)
{
    g_fake_primask = v & 1U;
}

uint32_t bm_get_basepri(void)
{
    return g_fake_basepri;
}

void bm_set_basepri(uint32_t v)
{
    g_fake_basepri = v & 0xFFU;
}

uint32_t bm_get_msp(void)
{
    return g_fake_msp;
}

uint32_t bm_get_psp(void)
{
    return g_fake_psp;
}

uint32_t bm_get_control(void)
{
    return g_fake_control;
}

void bm_set_control(uint32_t v)
{
    g_fake_control = v;
}

void bm_wfi(void)
{
    g_fake_wfi_count++;
    if (g_fake_wfi_hook != NULL) {
        g_fake_wfi_hook();
    }
}

void bm_nop(void)
{
    /* A requested system reset spins on nop: leave the spin on the host. */
    if ((g_fake_reset_jmp != NULL) && ((bm_fake_get(0xE000ED0CUL) & BM_SCB_AIRCR_SYSRESETREQ) != 0U)) {
        longjmp(*g_fake_reset_jmp, 1);
    }
}

void bm_bkpt(void)
{
    g_fake_bkpt_count++;
}

uint32_t bm_get_pc(void)
{
    return 0x08001234UL;
}
