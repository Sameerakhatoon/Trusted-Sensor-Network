/* SPDX-License-Identifier: Apache-2.0 */
/*
 * BME280 temperature, pressure and humidity sensor (section 6.14,
 * Bosch BST-BME280-DS002).
 *
 * The compensation functions are pure integer code written from the
 * datasheet's formulas (32-bit for temperature and humidity, the 64-bit
 * variant for pressure) and are host tested against the BMP280 worked
 * example and a double-precision reference (UT-BME-03).
 */
#ifndef BME280_H
#define BME280_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

#define BME280_REG_CHIP_ID   0xD0U
#define BME280_REG_RESET     0xE0U
#define BME280_REG_CTRL_HUM  0xF2U
#define BME280_REG_STATUS    0xF3U
#define BME280_REG_CTRL_MEAS 0xF4U
#define BME280_REG_CONFIG    0xF5U
#define BME280_REG_DATA      0xF7U
#define BME280_REG_CALIB0    0x88U
#define BME280_REG_CALIB1    0xE1U
#define BME280_CHIP_ID       0x60U
#define BMP280_CHIP_ID       0x58U
#define BME280_RESET_CMD     0xB6U
#define BME280_SKIP_20       0x80000L
#define BME280_SKIP_16       0x8000L

typedef struct {
    uint16_t T1;
    int16_t T2, T3;
    uint16_t P1;
    int16_t P2, P3, P4, P5, P6, P7, P8, P9;
    uint8_t H1;
    int16_t H2;
    uint8_t H3;
    int16_t H4, H5;
    int8_t H6;
} bme280_calib_t;

typedef struct {
    int32_t temp_c100;    /* 0.01 degC */
    uint32_t press_q24_8; /* Pa in Q24.8 */
    uint32_t hum_q22_10;  /* %RH in Q22.10 */
} bme280_sample_t;

typedef struct {
    bm_err_t (*write_reg)(void *ctx, uint8_t reg, uint8_t value);
    bm_err_t (*read_regs)(void *ctx, uint8_t reg, uint8_t *out, size_t n);
    void (*delay_us)(uint32_t us);
    void *ctx;
} bme280_bus_t;

typedef enum { BME280_DETECTED = 0, BMP280_DETECTED = 1 } bme280_variant_t;

typedef struct {
    const bme280_bus_t *bus;
    uint8_t addr7;
    bme280_variant_t variant;
    bme280_calib_t calib;
    uint8_t osrs_t, osrs_p, osrs_h; /* 1 = x1 ... 5 = x16 */
} bme280_t;

/* Chip ID 0x60 required; 0x58 sets variant BMP280_DETECTED and returns
 * BM_ERR_UNSUPPORTED (a common mislabelled module with no humidity); any
 * other ID is BM_ERR_HW (BM-BME-01). */
bm_err_t bme280_init(bme280_t *dev, const bme280_bus_t *bus, uint8_t addr7) BM_MUST_CHECK;
bm_err_t bme280_measure(bme280_t *dev, bme280_sample_t *out) BM_MUST_CHECK;

/* Pure helpers (host tested). */
void bme280_unpack_calib(const uint8_t c0[26], const uint8_t c1[7], bme280_calib_t *out);
uint32_t bme280_max_meas_time_us(uint8_t osrs_t, uint8_t osrs_p, uint8_t osrs_h);
int32_t bme280_comp_temp(const bme280_calib_t *c, int32_t adc_T, int32_t *t_fine);
uint32_t bme280_comp_press(const bme280_calib_t *c, int32_t adc_P, int32_t t_fine);
uint32_t bme280_comp_hum(const bme280_calib_t *c, int32_t adc_H, int32_t t_fine);
/* Split a 0xF7..0xFE burst into raw adc values; BM_ERR_STATE when any is the
 * skipped-measurement value (BM-BME-08). */
bm_err_t bme280_parse_raw(const uint8_t d[8], int32_t *adc_P, int32_t *adc_T, int32_t *adc_H);

#endif /* BME280_H */
