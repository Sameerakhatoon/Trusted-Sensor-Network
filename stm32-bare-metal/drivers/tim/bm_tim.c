/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_tim.h"

#include <stddef.h>

#include "bm_clock.h"
#include "bm_cpu.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"

static uint32_t s_arr4;
static bm_ic_cb_t s_ic_cb;
static void *s_ic_ctx;
static bool s_ic_overflow;
static bm_ic_stats_t s_ic_stats = {.last_result = BM_ERR_STATE};
static volatile uint32_t s_pwm_periods;
static bm_tim_periodic_cb_t s_per_cb;
static void *s_per_ctx;

bm_err_t bm_tim_calc(uint32_t clk_hz, uint32_t freq_hz, uint16_t *psc, uint32_t *arr, uint32_t arr_max)
{
    if ((freq_hz == 0U) || (clk_hz < freq_hz) || (psc == NULL) || (arr == NULL) || (arr_max < 1U)) {
        return BM_ERR_BADARG;
    }
    const uint64_t total = ((uint64_t)clk_hz + (freq_hz / 2U)) / freq_hz; /* timer ticks per period */
    uint64_t p0 = (total + (uint64_t)arr_max) / ((uint64_t)arr_max + 1U); /* smallest PSC + 1 that fits */
    if (p0 == 0U) {
        p0 = 1U;
    }
    uint64_t best_err = UINT64_MAX;
    for (uint64_t p = p0; (p <= 65536U) && (p < (p0 + 64U)); p++) {
        const uint64_t a = ((uint64_t)clk_hz + ((p * freq_hz) / 2U)) / (p * freq_hz);
        if ((a < 2U) || ((a - 1U) > arr_max)) {
            continue;
        }
        /* error in parts per million of the requested frequency */
        const uint64_t actual_x = (uint64_t)clk_hz * 1000000ULL / (p * a);
        const uint64_t want_x = (uint64_t)freq_hz * 1000000ULL;
        const uint64_t err = (actual_x > want_x) ? (actual_x - want_x) : (want_x - actual_x);
        if (err < best_err) {
            best_err = err;
            *psc = (uint16_t)(p - 1U);
            *arr = (uint32_t)(a - 1U);
        }
        if (err == 0U) {
            break;
        }
    }
    if (best_err == UINT64_MAX) {
        return BM_ERR_BADARG;
    }
    /* best_err is in micro-hertz scaled: relative error = err / want_x. */
    if ((best_err * 1000U) > ((uint64_t)freq_hz * 1000000ULL)) {
        return BM_ERR_BADARG; /* worse than 0.1 percent */
    }
    return BM_OK;
}

bm_err_t bm_pwm_init(uint8_t channel_mask)
{
    if ((channel_mask == 0U) || (channel_mask > 0x0FU)) {
        return BM_ERR_BADARG;
    }
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_TIM4EN);
    bm_tim_regs_t *t = BM_TIM(BM_TIM4_BASE);
    BM_WR(t->CR1, 0U);
    /* PWM mode 1 (OCxM = 110) with output-compare preload on every channel. */
    BM_WR(t->CCMR1, BM_FIELD(6U, 4U) | BM_BIT(3) | BM_FIELD(6U, 12U) | BM_BIT(11));
    BM_WR(t->CCMR2, BM_FIELD(6U, 4U) | BM_BIT(3) | BM_FIELD(6U, 12U) | BM_BIT(11));
    uint32_t ccer = 0U;
    for (uint32_t ch = 0U; ch < 4U; ch++) {
        if ((channel_mask & BM_BIT(ch)) != 0U) {
            ccer |= BM_BIT(4U * ch); /* CCxE */
        }
    }
    BM_WR(t->CCER, ccer);
    BM_WR(t->CR1, BM_TIM_CR1_ARPE);
    return BM_OK;
}

bm_err_t bm_pwm_set(uint8_t ch, uint32_t freq_hz, uint16_t duty_permille)
{
    if ((ch < 1U) || (ch > 4U) || (duty_permille > 1000U)) {
        return BM_ERR_BADARG;
    }
    uint16_t psc = 0U;
    uint32_t arr = 0U;
    const bm_err_t err = bm_tim_calc(bm_clock_hz(BM_CLK_TIMCLK1), freq_hz, &psc, &arr, 0xFFFFU);
    if (err != BM_OK) {
        return err;
    }
    bm_tim_regs_t *t = BM_TIM(BM_TIM4_BASE);
    s_arr4 = arr;
    BM_WR(t->PSC, psc);
    BM_WR(t->ARR, arr);
    BM_WR(t->CCR[ch - 1U], (uint32_t)(((uint64_t)(arr + 1U) * duty_permille) / 1000U));
    if ((BM_RD(t->CR1) & BM_TIM_CR1_CEN) == 0U) {
        /* Load the preloaded PSC, ARR and CCR before the first period
         * (BM-TIM-01); URS keeps the UG from raising an interrupt. */
        BM_SET(t->CR1, BM_TIM_CR1_URS);
        BM_WR(t->EGR, BM_TIM_EGR_UG);
        BM_SET(t->CR1, BM_TIM_CR1_CEN);
    }
    return BM_OK;
}

bm_err_t bm_pwm_duty(uint8_t ch, uint16_t duty_permille)
{
    if ((ch < 1U) || (ch > 4U) || (duty_permille > 1000U)) {
        return BM_ERR_BADARG;
    }
    /* Preload: the new duty takes effect at the next update, no glitch. */
    BM_WR(BM_TIM(BM_TIM4_BASE)->CCR[ch - 1U], (uint32_t)(((uint64_t)(s_arr4 + 1U) * duty_permille) / 1000U));
    return BM_OK;
}

bm_err_t bm_pwm_count_periods(bool enable)
{
    bm_tim_regs_t *t = BM_TIM(BM_TIM4_BASE);
    if (!enable) {
        BM_CLR(t->DIER, BM_TIM_DIER_UIE);
        return BM_OK;
    }
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_TIM4EN);
    BM_WR(t->SR, ~BM_TIM_SR_UIF & 0xFFFFUL); /* rc_w0: clear UIF only */
    BM_SET(t->DIER, BM_TIM_DIER_UIE);
    return bm_nvic_enable(BM_IRQ_TIM4, BM_PRIO_TEST);
}

uint32_t bm_pwm_periods(void)
{
    return s_pwm_periods;
}

/* Core cycles per timer tick for a timer on APB1 with prescaler psc. */
static uint32_t apb1_tick_cycles(uint32_t psc)
{
    const uint32_t timclk = bm_clock_hz(BM_CLK_TIMCLK1);
    if (timclk == 0U) {
        return 0U;
    }
    return (psc + 1U) * (bm_clock_hz(BM_CLK_HCLK) / timclk);
}

uint32_t bm_pwm_period_cycles(void)
{
    bm_tim_regs_t *t = BM_TIM(BM_TIM4_BASE);
    const uint32_t cnt = BM_RD(t->CNT);
    return cnt * apb1_tick_cycles(BM_RD(t->PSC));
}

void bm_pwm_isr(void)
{
    bm_tim_regs_t *t = BM_TIM(BM_TIM4_BASE);
    if ((BM_RD(t->SR) & BM_TIM_SR_UIF) != 0U) {
        BM_WR(t->SR, ~BM_TIM_SR_UIF & 0xFFFFUL);
        s_pwm_periods++;
    }
}

void TIM4_IRQHandler(void);
void TIM4_IRQHandler(void)
{
    bm_pwm_isr();
    bm_dsb();
}

bm_err_t bm_tim_periodic_start(uint32_t freq_hz, bm_tim_periodic_cb_t cb, void *ctx)
{
    uint16_t psc = 0U;
    uint32_t arr = 0U;
    const bm_err_t err = bm_tim_calc(bm_clock_hz(BM_CLK_TIMCLK1), freq_hz, &psc, &arr, 0xFFFFU);
    if ((err != BM_OK) || (cb == NULL)) {
        return BM_ERR_BADARG;
    }
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_TIM14EN);
    bm_tim_regs_t *t = BM_TIM(BM_TIM14_BASE);
    BM_WR(t->CR1, 0U);
    BM_WR(t->DIER, 0U);
    s_per_cb = cb;
    s_per_ctx = ctx;
    BM_WR(t->PSC, psc);
    BM_WR(t->ARR, arr);
    BM_WR(t->CR1, BM_TIM_CR1_URS); /* the UG below loads PSC without an interrupt */
    BM_WR(t->EGR, BM_TIM_EGR_UG);
    BM_WR(t->SR, 0U);
    BM_WR(t->DIER, BM_TIM_DIER_UIE);
    BM_SET(t->CR1, BM_TIM_CR1_CEN);
    return bm_nvic_enable(BM_IRQ_TIM8_TRG_COM_TIM14, BM_PRIO_TEST);
}

void bm_tim_periodic_stop(void)
{
    bm_tim_regs_t *t = BM_TIM(BM_TIM14_BASE);
    BM_WR(t->CR1, 0U);
    BM_WR(t->DIER, 0U);
    BM_WR(t->SR, 0U);
    bm_nvic_disable(BM_IRQ_TIM8_TRG_COM_TIM14);
    bm_nvic_clear_pending(BM_IRQ_TIM8_TRG_COM_TIM14);
}

uint32_t bm_tim_periodic_cycles(void)
{
    bm_tim_regs_t *t = BM_TIM(BM_TIM14_BASE);
    const uint32_t cnt = BM_RD(t->CNT);
    return cnt * apb1_tick_cycles(BM_RD(t->PSC));
}

void bm_tim_periodic_isr(void)
{
    bm_tim_regs_t *t = BM_TIM(BM_TIM14_BASE);
    if ((BM_RD(t->SR) & BM_TIM_SR_UIF) != 0U) {
        BM_WR(t->SR, ~BM_TIM_SR_UIF & 0xFFFFUL);
        if (s_per_cb != NULL) {
            s_per_cb(s_per_ctx);
        }
    }
}

void TIM8_TRG_COM_TIM14_IRQHandler(void);
void TIM8_TRG_COM_TIM14_IRQHandler(void)
{
    bm_tim_periodic_isr();
    bm_dsb();
}

bm_err_t bm_ic_process(uint32_t sr, uint32_t ccr1, uint32_t ccr2, bool *overflowed, uint32_t *period_us,
                       uint32_t *high_us, bool *overcapture)
{
    *overcapture = (sr & (BM_TIM_SR_CC1OF | BM_TIM_SR_CC2OF)) != 0U;
    if ((sr & BM_TIM_SR_CC1IF) == 0U) {
        /* No new period. An update means the counter wrapped: the next
         * period is longer than the window. */
        if ((sr & BM_TIM_SR_UIF) != 0U) {
            *overflowed = true;
        }
        return BM_ERR_STATE;
    }
    if (*overflowed || ((sr & BM_TIM_SR_UIF) != 0U)) {
        *overflowed = false;
        return BM_ERR_RANGE;
    }
    /* Slave reset mode: the counter restarts at each rising edge, so CCR1
     * is the period and CCR2 the high time, in 1 us ticks. */
    *period_us = ccr1 + 1U;
    *high_us = ccr2 + 1U;
    return BM_OK;
}

bm_err_t bm_ic_init(bm_ic_cb_t cb, void *ctx)
{
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_TIM3EN);
    bm_tim_regs_t *t = BM_TIM(BM_TIM3_BASE);
    s_ic_cb = cb;
    s_ic_ctx = ctx;
    s_ic_overflow = false;
    BM_WR(t->CR1, 0U);
    BM_WR(t->PSC, (bm_clock_hz(BM_CLK_TIMCLK1) / 1000000UL) - 1U); /* 1 MHz count */
    BM_WR(t->ARR, 0xFFFFU);
    /* CC1S = 01 (IC1 on TI1), CC2S = 10 (IC2 on TI1). */
    BM_WR(t->CCMR1, BM_FIELD(1U, 0U) | BM_FIELD(2U, 8U));
    /* CC1 rising, CC2 falling (CC2P), both enabled. */
    BM_WR(t->CCER, BM_BIT(0) | BM_BIT(4) | BM_BIT(5));
    /* TS = 101 (TI1FP1), SMS = 100 (reset mode). */
    BM_WR(t->SMCR, BM_FIELD(5U, BM_TIM_SMCR_TS_Pos) | BM_FIELD(4U, BM_TIM_SMCR_SMS_Pos));
    BM_SET(t->CR1, BM_TIM_CR1_URS); /* update only on overflow, not on the slave reset */
    BM_WR(t->EGR, BM_TIM_EGR_UG);
    BM_WR(t->SR, 0U);
    BM_WR(t->DIER, BM_TIM_DIER_CC1IE | BM_TIM_DIER_UIE);
    BM_SET(t->CR1, BM_TIM_CR1_CEN);
    return bm_nvic_enable(BM_IRQ_TIM3, BM_PRIO_TIM3_IC);
}

void bm_ic_isr(void)
{
    bm_tim_regs_t *t = BM_TIM(BM_TIM3_BASE);
    const uint32_t sr = BM_RD(t->SR);
    const uint32_t ccr1 = BM_RD(t->CCR[0]); /* reading CCR1 clears CC1IF */
    const uint32_t ccr2 = BM_RD(t->CCR[1]);
    BM_WR(t->SR, ~(sr & (BM_TIM_SR_UIF | BM_TIM_SR_CC1OF | BM_TIM_SR_CC2OF | BM_TIM_SR_CC2IF)) & 0xFFFFUL);
    uint32_t period = 0U;
    uint32_t high = 0U;
    bool oc = false;
    const bm_err_t r = bm_ic_process(sr, ccr1, ccr2, &s_ic_overflow, &period, &high, &oc);
    if (oc) {
        s_ic_stats.overcaptures++;
    }
    if (r != BM_ERR_STATE) {
        s_ic_stats.last_result = r;
    }
    if (r == BM_ERR_RANGE) {
        s_ic_stats.range_errors++;
    } else if (r == BM_OK) {
        s_ic_stats.captures++;
        s_ic_stats.last_period_us = period;
        s_ic_stats.last_high_us = high;
        if (s_ic_cb != NULL) {
            s_ic_cb(period, high, s_ic_ctx);
        }
    } else {
        /* no capture this time */
    }
}

void bm_ic_get_stats(bm_ic_stats_t *out)
{
    if (out != NULL) {
        *out = s_ic_stats;
    }
}

void TIM3_IRQHandler(void);
void TIM3_IRQHandler(void)
{
    bm_ic_isr();
    bm_dsb();
}

bm_err_t bm_lsi_measure(uint32_t *lsi_hz)
{
    if (lsi_hz == NULL) {
        return BM_ERR_BADARG;
    }
    BM_SET(BM_RCC->CSR, BM_RCC_CSR_LSION);
    if (bm_wait_reg(&BM_RCC->CSR, BM_RCC_CSR_LSIRDY, BM_RCC_CSR_LSIRDY, 1000U) != BM_OK) {
        return BM_ERR_TIMEOUT; /* tsu(LSI) is 40 us max (DS8626 Table 35) */
    }
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_TIM5EN);
    bm_tim_regs_t *t = BM_TIM(BM_TIM5_BASE);
    BM_WR(t->CR1, 0U);
    BM_WR(t->OR, BM_FIELD(BM_TIM5_OR_TI4_RMP_LSI, BM_TIM5_OR_TI4_RMP_Pos)); /* TI4 = LSI */
    BM_WR(t->PSC, 0U);
    BM_WR(t->ARR, 0xFFFFFFFFUL);
    BM_WR(t->CCMR2, BM_FIELD(1U, 8U)); /* CC4S = 01: IC4 on TI4, no prescaler */
    BM_WR(t->CCER, BM_BIT(12));        /* CC4E, rising */
    BM_WR(t->EGR, BM_TIM_EGR_UG);
    BM_WR(t->SR, 0U);
    BM_SET(t->CR1, BM_TIM_CR1_CEN);
    uint32_t first = 0U;
    uint32_t last = 0U;
    bm_err_t err = BM_OK;
    for (uint32_t n = 0U; (n <= 8U) && (err == BM_OK); n++) {
        /* One LSI period is at most 1 / 17 kHz = 59 us; allow 200 us. */
        err = bm_wait_reg(&t->SR, BM_TIM_SR_CC4IF, BM_TIM_SR_CC4IF, 200U);
        const uint32_t c = BM_RD(t->CCR[3]); /* clears CC4IF */
        if (n == 0U) {
            first = c;
        }
        last = c;
    }
    BM_WR(t->CR1, 0U);
    BM_WR(t->OR, 0U);
    if (err != BM_OK) {
        return err;
    }
    const uint32_t ticks = last - first;
    if (ticks == 0U) {
        return BM_ERR_HW;
    }
    *lsi_hz = (uint32_t)(((uint64_t)bm_clock_hz(BM_CLK_TIMCLK1) * 8U + (ticks / 2U)) / ticks);
    return BM_OK;
}
