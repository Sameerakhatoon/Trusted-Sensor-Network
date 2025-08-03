/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_sys.h"

#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_regs.h"

uint32_t g_bm_hclk_hz = 16000000UL;

void bm_rcc_enable(volatile uint32_t *enr, uint32_t mask)
{
    bm_reg_write(enr, bm_reg_read(enr) | mask);
    (void)bm_reg_read(enr); /* RCC errata: delay before the first access */
    bm_dsb();
}

void bm_rcc_disable(volatile uint32_t *enr, uint32_t mask)
{
    bm_reg_write(enr, bm_reg_read(enr) & ~mask);
}

void bm_rcc_reset(volatile uint32_t *rstr, uint32_t mask)
{
    bm_reg_write(rstr, bm_reg_read(rstr) | mask);
    (void)bm_reg_read(rstr);
    bm_reg_write(rstr, bm_reg_read(rstr) & ~mask);
    (void)bm_reg_read(rstr);
}

void bm_dwt_init(void)
{
    BM_SET(BM_COREDEBUG->DEMCR, BM_DEMCR_TRCENA);
    if ((BM_RD(BM_DWT->CTRL) & BM_DWT_CTRL_CYCCNTENA) == 0U) {
        BM_WR(BM_DWT->CYCCNT, 0U);
        BM_SET(BM_DWT->CTRL, BM_DWT_CTRL_CYCCNTENA);
    }
}

uint32_t bm_dwt_cycles(void)
{
    return BM_RD(BM_DWT->CYCCNT);
}

static uint32_t cycles_per_us(void)
{
    uint32_t c = g_bm_hclk_hz / 1000000UL;
    return (c == 0U) ? 1U : c;
}

bm_err_t bm_wait_reg(const volatile uint32_t *reg, uint32_t mask, uint32_t expected,
                     uint32_t timeout_us)
{
    const uint32_t start = bm_dwt_cycles();
    const uint32_t limit = timeout_us * cycles_per_us();
    /* Second bound: one loop pass is at least a few cycles, so 64 passes per
     * microsecond is generous and still finite if CYCCNT is stopped. */
    uint64_t iterations = (uint64_t)timeout_us * 64U + 64U;

    while ((bm_reg_read(reg) & mask) != expected) {
        if ((uint32_t)(bm_dwt_cycles() - start) >= limit) {
            return ((bm_reg_read(reg) & mask) == expected) ? BM_OK : BM_ERR_TIMEOUT;
        }
        if (--iterations == 0U) {
            return BM_ERR_TIMEOUT;
        }
    }
    return BM_OK;
}

void bm_delay_us(uint32_t us)
{
    const uint32_t start = bm_dwt_cycles();
    const uint32_t wait = us * cycles_per_us();
    while ((uint32_t)(bm_dwt_cycles() - start) < wait) {
    }
}

void bm_bkp_unlock(void)
{
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_PWREN);
    BM_SET(BM_PWR->CR, BM_PWR_CR_DBP);
    /* Erratum: delay between setting DBP and the protection being lifted;
     * read PWR_CR back before the first backup domain write (BM-RTC-01). */
    (void)BM_RD(BM_PWR->CR);
    bm_dsb();
}

uint32_t bm_bkp_read(uint8_t idx)
{
    if (idx >= 20U) {
        return 0U;
    }
    return BM_RD(BM_RTC->BKP[idx]);
}

void bm_bkp_write(uint8_t idx, uint32_t value)
{
    if (idx >= 20U) {
        return;
    }
    bm_bkp_unlock();
    BM_WR(BM_RTC->BKP[idx], value);
}

void bm_bkpsram_enable(void)
{
    bm_bkp_unlock();
    bm_rcc_enable(&BM_RCC->AHB1ENR, BM_RCC_AHB1ENR_BKPSRAMEN);
}

_Noreturn void bm_sys_reset(bm_swreset_reason_t reason)
{
    bm_bkp_write(BM_BKP_REG_RESET_REASON, BM_RESET_REASON_MARK | (uint32_t)reason);
    bm_dsb();
    BM_WR(BM_SCB->AIRCR, BM_SCB_AIRCR_VECTKEY | (BM_RD(BM_SCB->AIRCR) & BM_SCB_AIRCR_PRIGROUP_Msk) |
                             BM_SCB_AIRCR_SYSRESETREQ);
    bm_dsb();
    for (;;) {
        bm_nop();
    }
}

uint32_t bm_sys_idcode(void)
{
    return BM_RD(BM_DBGMCU->IDCODE);
}

bool bm_sys_debugger_attached(void)
{
    return (BM_RD(BM_COREDEBUG->DHCSR) & BM_DHCSR_C_DEBUGEN) != 0U;
}
