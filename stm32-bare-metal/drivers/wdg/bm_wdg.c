/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_wdg.h"

#include <stddef.h>

#include "bm_clock.h"
#include "bm_cpu.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"

static uint32_t s_lsi_hz = BM_LSI_NOMINAL_HZ;
static bool s_hw_started;

bm_err_t bm_iwdg_calc(uint32_t timeout_ms, uint32_t lsi_hz, bm_iwdg_cfg_t *out)
{
    if ((out == NULL) || (lsi_hz == 0U) || (timeout_ms == 0U)) {
        return BM_ERR_BADARG;
    }
    for (uint8_t pr = 0U; pr <= 6U; pr++) {
        const uint32_t div = 4UL << pr;
        /* ticks = timeout x lsi / div; RLR = ticks - 1 */
        const uint64_t ticks = (((uint64_t)timeout_ms * lsi_hz) + ((uint64_t)div * 500U)) / ((uint64_t)div * 1000U);
        if ((ticks >= 1U) && (ticks <= 0x1000U)) {
            out->pr = pr;
            out->rlr = (uint16_t)(ticks - 1U);
            return BM_OK;
        }
    }
    return BM_ERR_RANGE;
}

uint32_t bm_iwdg_timeout_us(const bm_iwdg_cfg_t *cfg, uint32_t lsi_hz)
{
    const uint64_t div = 4ULL << cfg->pr;
    return (uint32_t)(((uint64_t)(cfg->rlr + 1U) * div * 1000000ULL) / lsi_hz);
}

uint32_t bm_wwdg_tick_ns(uint32_t pclk1_hz, uint8_t wdgtb)
{
    return (uint32_t)((4096ULL * (1ULL << (wdgtb & 3U)) * 1000000000ULL) / pclk1_hz);
}

void bm_iwdg_set_lsi_hz(uint32_t lsi_hz)
{
    if ((lsi_hz >= 10000U) && (lsi_hz <= 60000U)) {
        s_lsi_hz = lsi_hz;
    }
}

bool bm_iwdg_hw_started(void)
{
    return s_hw_started;
}

bm_err_t bm_iwdg_wait_idle(void)
{
    /* PR and RLR updates take up to 5 LSI periods: about 300 us at 17 kHz. */
    return bm_wait_reg(&BM_IWDG->SR, BM_IWDG_SR_PVU | BM_IWDG_SR_RVU, 0U, 2000U);
}

bm_err_t bm_iwdg_start(uint32_t timeout_ms)
{
    bm_iwdg_cfg_t c;
    bm_err_t err = bm_iwdg_calc(timeout_ms, s_lsi_hz, &c);
    if (err != BM_OK) {
        return err;
    }
    /* A hardware watchdog (WDG_SW = 0) starts the IWDG at reset and turns
     * the LSI on; the driver adapts and only reprograms the timeout. */
    s_hw_started = (BM_RD(BM_RCC->CSR) & BM_RCC_CSR_LSIRDY) != 0U;
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_START);
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_UNLOCK);
    BM_WR(BM_IWDG->PR, c.pr);
    BM_WR(BM_IWDG->RLR, c.rlr);
    err = bm_iwdg_wait_idle();
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_REFRESH);
    return err;
}

bm_err_t bm_iwdg_reload(uint32_t timeout_ms)
{
    bm_iwdg_cfg_t c;
    const bm_err_t err = bm_iwdg_calc(timeout_ms, s_lsi_hz, &c);
    if (err != BM_OK) {
        return err;
    }
    if ((BM_RD(BM_IWDG->SR) & (BM_IWDG_SR_PVU | BM_IWDG_SR_RVU)) != 0U) {
        return BM_ERR_BUSY;
    }
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_UNLOCK);
    BM_WR(BM_IWDG->PR, c.pr);
    BM_WR(BM_IWDG->RLR, c.rlr);
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_REFRESH);
    return BM_OK;
}

void bm_iwdg_refresh(void)
{
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_REFRESH);
}

static uint8_t s_window;

#if !(defined(BM_HOST) && BM_HOST)
extern const uint32_t bm_wwdg_entry_anchor;
#endif

bm_err_t bm_wwdg_start(uint8_t window, bool early_irq)
{
#if !(defined(BM_HOST) && BM_HOST)
    (void)*(const volatile uint32_t *)&bm_wwdg_entry_anchor; /* pull wwdg_entry.S out of the archive */
#endif
    if ((window < 0x40U) || (window > 0x7FU)) {
        return BM_ERR_BADARG;
    }
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_WWDGEN);
    s_window = window;
    BM_WR(BM_WWDG->CFR, BM_FIELD(3U, BM_WWDG_CFR_WDGTB_Pos) | window | (early_irq ? BM_WWDG_CFR_EWI : 0U));
    BM_WR(BM_WWDG->SR, 0U);
    bm_err_t err = BM_OK;
    if (early_irq) {
        err = bm_nvic_enable(BM_IRQ_WWDG, BM_PRIO_WWDG);
    }
    BM_WR(BM_WWDG->CR, BM_WWDG_CR_WDGA | 0x7FU);
    return err;
}

void bm_wwdg_refresh(void)
{
    BM_WR(BM_WWDG->CR, BM_WWDG_CR_WDGA | 0x7FU);
}

uint8_t bm_wwdg_counter(void)
{
    return (uint8_t)(BM_RD(BM_WWDG->CR) & 0x7FU);
}

void bm_wdg_debug_freeze(bool freeze)
{
    const uint32_t bits = BM_DBGMCU_APB1_FZ_DBG_IWDG_STOP | BM_DBGMCU_APB1_FZ_DBG_WWDG_STOP;
    if (freeze) {
        BM_SET(BM_DBGMCU->APB1_FZ, bits);
    } else {
        BM_CLR(BM_DBGMCU->APB1_FZ, bits);
    }
}

__attribute__((weak)) void bm_wwdg_early_hook(const uint32_t *frame, uint32_t exc_return)
{
    (void)frame;
    (void)exc_return;
}

/* Called from WWDG_IRQHandler (fault_entry style stub not needed: the
 * handler only needs the frame pointer, read here with MRS). */
void bm_wwdg_isr(const uint32_t *frame, uint32_t exc_return);
void bm_wwdg_isr(const uint32_t *frame, uint32_t exc_return)
{
    BM_WR(BM_WWDG->SR, 0U); /* clear EWIF */
    bm_wwdg_early_hook(frame, exc_return);
    /* Let the reset happen: no refresh here (BM-WDG-06). */
}
