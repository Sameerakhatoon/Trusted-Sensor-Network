/*
 * sensors.h - the sensor maths, free of drivers so the host can test it:
 *   biquad low-pass, decimation and vibration RMS for the accelerometer
 *   (6.15, FW-ACC-04, FW-ACC-05), and the Bosch BME280 integer
 *   compensation with the firmware's moving average and range checks
 *   (6.16, FW-ENV-04, FW-ENV-05).
 */
#ifndef SENSORS_H
#define SENSORS_H

#include <stdbool.h>
#include <stdint.h>

/* Transposed direct form II biquad, single precision. */
typedef struct {
    float b0, b1, b2, a1, a2, z1, z2;
} biquad_t;

static inline float biquad_step(biquad_t *f, float x)
{
    float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}

typedef struct {
    biquad_t lp[3];      /* x, y, z low-pass at 20 Hz (fs 400 Hz) */
    biquad_t hp;         /* magnitude high-pass at 1 Hz for vibration */
    uint8_t phase;       /* decimation 400 Hz -> 50 Hz */
    float out[3];        /* last decimated output, mg */
    double sum_sq;
    float peak;
    uint16_t n;
    uint16_t window;     /* samples per RMS window (400 = 1 s) */
    float rms, last_peak;
    uint16_t last_n;
    bool rms_ready;
} acc_filter_t;

void acc_filter_init(acc_filter_t *f);
/* One 400 Hz sample in mg. Returns true when a decimated output is ready. */
bool acc_filter_push(acc_filter_t *f, float x, float y, float z);

/* ---- BME280 ----------------------------------------------------------- */
typedef struct {
    uint16_t T1;
    int16_t T2, T3;
    uint16_t P1;
    int16_t P2, P3, P4, P5, P6, P7, P8, P9;
    uint8_t H1, H3;
    int16_t H2, H4, H5;
    int8_t H6;
} bme280_calib_t;

/* Parse the two calibration blocks: 0x88..0xA1 (26 bytes) and 0xE1..0xE7. */
void bme280_parse_calib(const uint8_t a[26], const uint8_t b[7], bme280_calib_t *c);
int32_t bme280_temp(const bme280_calib_t *c, int32_t adc_t, int32_t *t_fine); /* 0.01 C */
uint32_t bme280_press(const bme280_calib_t *c, int32_t adc_p, int32_t t_fine); /* Q24.8 Pa */
uint32_t bme280_hum(const bme280_calib_t *c, int32_t adc_h, int32_t t_fine);   /* Q22.10 %RH */

typedef struct {
    float t_c, rh, p_pa;
    bool primed;
    bool valid;
} env_filter_t;

/* EMA alpha 0.2 and the range check of FW-ENV-05. Returns validity. */
bool env_filter_push(env_filter_t *f, float t_c, float rh, float p_pa);

#endif
