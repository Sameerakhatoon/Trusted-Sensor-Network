/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_adc.h"

#include <stdbool.h>
#include <stddef.h>

#include "bm_clock.h"
#include "bm_cpu.h"
#include "bm_dma.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"
#include "bm_tim.h"

#define DMA_CTRL   2U
#define DMA_STREAM 4U
#define DMA_CH     0U
#define CH_TEMP    16U
#define CH_VREF    17U
#define CH_EXT     1U

static uint16_t s_buf[3] __attribute__((section(".dma_bss"), aligned(4)));
static bm_adc_cb_t s_cb;
static void *s_ctx;
static bm_adc_result_t s_last;
static uint32_t s_seq;
static bm_adc_stats_t s_stats;
static uint16_t s_rate;
static bool s_circular;

uint16_t bm_adc_vdda_mv(uint16_t vref_raw, uint16_t vrefint_cal)
{
    if (vref_raw == 0U) {
        return 0U;
    }
    return (uint16_t)(((3300UL * vrefint_cal) + (vref_raw / 2U)) / vref_raw);
}

uint16_t bm_adc_raw_to_mv(uint16_t raw, uint16_t vdda_mv)
{
    return (uint16_t)(((uint32_t)raw * vdda_mv + 2047U) / 4095U);
}

int16_t bm_adc_temp_c10(uint16_t ts_raw, uint16_t vdda_mv, uint16_t cal1, uint16_t cal2)
{
    if (cal2 <= cal1) {
        return INT16_MIN;
    }
    /* The calibration points were taken at 3.3 V: scale the reading to what
     * it would have been at 3.3 V before interpolating. */
    const int32_t ts_3v3 = (int32_t)(((uint32_t)ts_raw * vdda_mv + 1650U) / 3300U);
    const int32_t num = (ts_3v3 - (int32_t)cal1) * 800; /* (110 - 30) x 10 */
    const int32_t den = (int32_t)cal2 - (int32_t)cal1;
    /* round to nearest, symmetric for negative values */
    const int32_t q = (num >= 0) ? ((num + (den / 2)) / den) : ((num - (den / 2)) / den);
    return (int16_t)(300 + q);
}

/* Factory calibration words in system memory, read as 32-bit words through
 * the register layer so host tests can preset them. */
typedef struct {
    volatile uint32_t w[16];
} bm_cal_block_t;
#define BM_CAL_BLOCK_BASE 0x1FFF7A00UL

static uint16_t cal_read(uintptr_t addr)
{
    bm_cal_block_t *c = BM_PERIPH(bm_cal_block_t, BM_CAL_BLOCK_BASE);
    const uint32_t w = BM_RD(c->w[(addr - BM_CAL_BLOCK_BASE) / 4U]);
    return ((addr & 2U) != 0U) ? (uint16_t)(w >> 16) : (uint16_t)w;
}

static void publish(void)
{
    bm_adc_result_t r;
    r.seq = ++s_seq;
    r.raw[0] = s_buf[0];
    r.raw[1] = s_buf[1];
    r.raw[2] = s_buf[2];
    r.vdda_mv = bm_adc_vdda_mv(r.raw[1], cal_read(BM_VREFINT_CAL_ADDR));
    r.temp_c10 = bm_adc_temp_c10(r.raw[0], r.vdda_mv, cal_read(BM_TS_CAL1_ADDR), cal_read(BM_TS_CAL2_ADDR));
    r.ext_mv = bm_adc_raw_to_mv(r.raw[2], r.vdda_mv);
    if ((r.temp_c10 < -400) || (r.temp_c10 > 1050)) {
        /* -40 to 105 degC: outside means a wrong calibration address or a
         * broken reading (section 6.17 failure modes). */
        s_stats.range_warnings++;
    }
    s_last = r;
    s_stats.scans++;
    if (s_cb != NULL) {
        s_cb(&r, s_ctx);
    }
}

static void dma_cb(bm_dma_event_t ev, void *ctx)
{
    (void)ctx;
    if (ev == BM_DMA_EV_DONE) {
        publish();
        if (!s_circular) {
            /* Re-armed fallback when circular mode is refused (Renode 1.17,
             * docs/emulator-vs-hardware.md), as the UART driver does. */
            bm_ignore(bm_dma_rearm(DMA_CTRL, DMA_STREAM, s_buf, 3U));
        }
    } else if (ev == BM_DMA_EV_ERROR) {
        s_stats.dma_errors++;
    } else {
        /* half transfer not used */
    }
}

static bm_err_t start_dma(void)
{
    const bm_dma_cfg_t c = {.ctrl = DMA_CTRL,
                            .stream = DMA_STREAM,
                            .channel = DMA_CH,
                            .dir = BM_DMA_P2M,
                            .circular = true,
                            .minc = true,
                            .psize = 2U,
                            .msize = 2U,
                            .priority = 1U};
    bm_err_t err = bm_dma_config(&c, &BM_ADC1->DR, s_buf, 3U, dma_cb, NULL);
    s_circular = (err == BM_OK);
    if (err == BM_ERR_HW) {
        /* Circular mode refused (Renode 1.17): fall back to re-arming from
         * the TC interrupt, as the UART does. */
        bm_dma_cfg_t n = c;
        n.circular = false;
        err = bm_dma_config(&n, &BM_ADC1->DR, s_buf, 3U, dma_cb, NULL);
    }
    if (err == BM_OK) {
        err = bm_dma_start(DMA_CTRL, DMA_STREAM);
    }
    return err;
}

bm_err_t bm_adc_init(uint16_t rate_hz, bm_adc_cb_t cb, void *ctx)
{
    if (rate_hz == 0U) {
        return BM_ERR_BADARG;
    }
    s_cb = cb;
    s_ctx = ctx;
    s_rate = rate_hz;
    s_seq = 0U;
    bm_rcc_enable(&BM_RCC->APB2ENR, BM_RCC_APB2ENR_ADC1EN);
    BM_CLR(BM_ADC1->CR2, BM_ADC_CR2_ADON); /* sequence changes with the ADC off */
    /* ADCPRE = 01: PCLK2 / 4 = 21 MHz; TSVREFE wakes the sensor and Vrefint. */
    BM_WR(BM_ADC_COMMON->CCR, BM_FIELD(1U, BM_ADC_CCR_ADCPRE_Pos) | BM_ADC_CCR_TSVREFE);
    /* 480 cycles (111) on IN16 and IN17, 84 cycles (100) on IN1. */
    BM_WR(BM_ADC1->SMPR1, BM_FIELD(7U, (CH_TEMP - 10U) * 3U) | BM_FIELD(7U, (CH_VREF - 10U) * 3U));
    BM_WR(BM_ADC1->SMPR2, BM_FIELD(4U, CH_EXT * 3U));
    BM_WR(BM_ADC1->SQR1, BM_FIELD(2U, 20U)); /* L = 3 conversions - 1 */
    BM_WR(BM_ADC1->SQR3, BM_FIELD(CH_TEMP, 0U) | BM_FIELD(CH_VREF, 5U) | BM_FIELD(CH_EXT, 10U));
    BM_WR(BM_ADC1->CR1, BM_ADC_CR1_SCAN | BM_ADC_CR1_OVRIE);
    /* External trigger TIM8 TRGO (EXTSEL 1110), rising edge (EXTEN 01),
     * DMA with DDS so requests continue in circular mode. */
    BM_WR(BM_ADC1->CR2,
          BM_FIELD(0xEU, BM_ADC_CR2_EXTSEL_Pos) | BM_FIELD(1U, BM_ADC_CR2_EXTEN_Pos) | BM_ADC_CR2_DMA | BM_ADC_CR2_DDS);
    bm_err_t err = bm_dma_irq_enable(DMA_CTRL, DMA_STREAM, BM_PRIO_ADC_DMA);
    if (err == BM_OK) {
        err = bm_nvic_enable(BM_IRQ_ADC, BM_PRIO_ADC_DMA);
    }
    return err;
}

static bm_err_t trigger_timer(bool on)
{
    bm_tim_regs_t *t = BM_TIM(BM_TIM8_BASE);
    if (!on) {
        BM_CLR(t->CR1, BM_TIM_CR1_CEN);
        return BM_OK;
    }
    uint16_t psc = 0U;
    uint32_t arr = 0U;
    const bm_err_t err = bm_tim_calc(bm_clock_hz(BM_CLK_TIMCLK2), s_rate, &psc, &arr, 0xFFFFU);
    if (err != BM_OK) {
        return err;
    }
    bm_rcc_enable(&BM_RCC->APB2ENR, BM_RCC_APB2ENR_TIM8EN);
    BM_WR(t->CR1, 0U);
    BM_WR(t->PSC, psc);
    BM_WR(t->ARR, arr);
    BM_WR(t->CR2, BM_FIELD(2U, BM_TIM_CR2_MMS_Pos)); /* TRGO on update */
    BM_WR(t->EGR, BM_TIM_EGR_UG);
    BM_SET(t->CR1, BM_TIM_CR1_CEN);
    return BM_OK;
}

bm_err_t bm_adc_start(void)
{
    bm_err_t err = start_dma();
    if (err != BM_OK) {
        return err;
    }
    BM_SET(BM_ADC1->CR2, BM_ADC_CR2_ADON);
    bm_delay_us(3U); /* tSTAB, DS8626 Table 67 */
    return trigger_timer(true);
}

bm_err_t bm_adc_stop(void)
{
    bm_ignore(trigger_timer(false));
    BM_CLR(BM_ADC1->CR2, BM_ADC_CR2_ADON);
    return bm_dma_stop(DMA_CTRL, DMA_STREAM);
}

/* Overrun: the DMA did not read DR in time. Stop, clear, restart the scan
 * from the first channel (BM-ADC-06). */
void bm_adc_isr(void)
{
    const uint32_t sr = BM_RD(BM_ADC1->SR);
    if ((sr & BM_ADC_SR_OVR) != 0U) {
        s_stats.overruns++;
        bm_ignore(bm_adc_stop());
        BM_WR(BM_ADC1->SR, ~BM_ADC_SR_OVR & 0x3FUL);
        s_stats.restarts++;
        bm_ignore(bm_adc_start());
    }
}

void bm_adc_get_stats(bm_adc_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}

bm_err_t bm_adc_last(bm_adc_result_t *out)
{
    if ((out == NULL) || (s_last.seq == 0U)) {
        return BM_ERR_STATE;
    }
    *out = s_last;
    return BM_OK;
}

void ADC_IRQHandler(void);
void ADC_IRQHandler(void)
{
    bm_adc_isr();
    bm_dsb();
}
