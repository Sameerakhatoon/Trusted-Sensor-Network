/* SPDX-License-Identifier: Apache-2.0 */
/*
 * ADC1 scan: internal temperature sensor (IN16), Vrefint (IN17) and the
 * potentiometer on PA1 (IN1), triggered by TIM8 TRGO at 100 Hz, moved by
 * DMA2 stream 4 channel 0 in circular mode (section 6.17, RM0090 ADC).
 *
 * ADC clock PCLK2 / 4 = 21 MHz (DS8626 Table 67: 36 MHz maximum at VDDA 2.4 to
 * 3.6 V). Sampling 480 cycles on IN16 and IN17 (22.9 us, above the 10 us
 * minimum in DS8626 Tables 69 and 72), 84 cycles on IN1.
 *
 * Calibration (DS8626 Tables 70 and 73): VREFINT_CAL at 0x1FFF7A2A, TS_CAL1
 * (30 degC) at 0x1FFF7A2C, TS_CAL2 (110 degC) at 0x1FFF7A2E, all taken at
 * VDDA = 3.3 V. F407 only: on the F42x the sensor shares IN18 with VBAT.
 *
 * The sequence is changed only with the ADC off (ES0182 2.5.1). The
 * temperature sensor is for relative measurement; absolute readings rely on
 * the factory points (AN2834).
 */
#ifndef BM_ADC_H
#define BM_ADC_H

#include <stdint.h>

#include "bm_err.h"

typedef struct {
    uint32_t seq;      /* increments every scan, so a consumer sees gaps */
    int16_t temp_c10;  /* 0.1 degC */
    uint16_t vdda_mv;
    uint16_t ext_mv;
    uint16_t raw[3];   /* IN16, IN17, IN1 */
} bm_adc_result_t;

typedef void (*bm_adc_cb_t)(const bm_adc_result_t *r, void *ctx);

typedef struct {
    uint32_t scans;
    uint32_t overruns;
    uint32_t restarts;
    uint32_t range_warnings;
    uint32_t dma_errors;
} bm_adc_stats_t;

/* Pure (UT-ADC-01): VDDA = 3300 mV x VREFINT_CAL / Vrefint_raw. */
uint16_t bm_adc_vdda_mv(uint16_t vref_raw, uint16_t vrefint_cal);
/* Pure (UT-ADC-02): two-point calibration after scaling the reading to
 * VDDA = 3.3 V: T = 30 + (110 - 30) x (ts_3v3 - CAL1) / (CAL2 - CAL1). */
int16_t bm_adc_temp_c10(uint16_t ts_raw, uint16_t vdda_mv, uint16_t cal1, uint16_t cal2);
/* Pure: raw counts to millivolts at the measured VDDA. */
uint16_t bm_adc_raw_to_mv(uint16_t raw, uint16_t vdda_mv);

bm_err_t bm_adc_init(uint16_t rate_hz, bm_adc_cb_t cb, void *ctx) BM_MUST_CHECK;
bm_err_t bm_adc_start(void) BM_MUST_CHECK;
bm_err_t bm_adc_stop(void);
void bm_adc_get_stats(bm_adc_stats_t *out);
bm_err_t bm_adc_last(bm_adc_result_t *out);

/* Interrupt bodies, exported for host tests. */
void bm_adc_isr(void);

#endif /* BM_ADC_H */
