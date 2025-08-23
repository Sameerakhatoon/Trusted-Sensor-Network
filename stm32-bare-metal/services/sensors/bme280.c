/* SPDX-License-Identifier: Apache-2.0 */
#include "bme280.h"

#include <string.h>

static uint16_t u16le(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int16_t s16le(const uint8_t *p)
{
    return (int16_t)u16le(p);
}

void bme280_unpack_calib(const uint8_t c0[26], const uint8_t c1[7], bme280_calib_t *out)
{
    /* 0x88 to 0xA1 (datasheet Table 16, "compensation parameter storage"). */
    out->T1 = u16le(&c0[0]);
    out->T2 = s16le(&c0[2]);
    out->T3 = s16le(&c0[4]);
    out->P1 = u16le(&c0[6]);
    out->P2 = s16le(&c0[8]);
    out->P3 = s16le(&c0[10]);
    out->P4 = s16le(&c0[12]);
    out->P5 = s16le(&c0[14]);
    out->P6 = s16le(&c0[16]);
    out->P7 = s16le(&c0[18]);
    out->P8 = s16le(&c0[20]);
    out->P9 = s16le(&c0[22]);
    out->H1 = c0[25]; /* 0xA1; 0xA0 is unused */
    /* 0xE1 to 0xE7. dig_H4 and dig_H5 share 0xE5 as 4-bit halves and are
     * signed 12-bit values: H4 = E4[7:0] << 4 | E5[3:0], H5 = E6[7:0] << 4 |
     * E5[7:4], with E4 and E6 carrying the sign (BM-BME-03). */
    out->H2 = s16le(&c1[0]);
    out->H3 = c1[2];
    out->H4 = (int16_t)((int16_t)((int8_t)c1[3]) * 16 + (int16_t)(c1[4] & 0x0FU));
    out->H5 = (int16_t)((int16_t)((int8_t)c1[5]) * 16 + (int16_t)(c1[4] >> 4));
    out->H6 = (int8_t)c1[6];
}

uint32_t bme280_max_meas_time_us(uint8_t osrs_t, uint8_t osrs_p, uint8_t osrs_h)
{
    /* Datasheet appendix "measurement time": t_max = 1.25 ms + 2.3 ms x
     * oversampling(T) + (2.3 ms x oversampling(P) + 0.575 ms) + (2.3 ms x
     * oversampling(H) + 0.575 ms); a skipped quantity adds nothing. */
    static const uint8_t factor[6] = {0U, 1U, 2U, 4U, 8U, 16U};
    uint32_t t = 1250U;
    if ((osrs_t > 0U) && (osrs_t <= 5U)) {
        t += 2300U * factor[osrs_t];
    }
    if ((osrs_p > 0U) && (osrs_p <= 5U)) {
        t += (2300U * factor[osrs_p]) + 575U;
    }
    if ((osrs_h > 0U) && (osrs_h <= 5U)) {
        t += (2300U * factor[osrs_h]) + 575U;
    }
    return t;
}

int32_t bme280_comp_temp(const bme280_calib_t *c, int32_t adc_T, int32_t *t_fine)
{
    const int32_t var1 = ((((adc_T >> 3) - ((int32_t)c->T1 << 1))) * (int32_t)c->T2) >> 11;
    const int32_t d = (adc_T >> 4) - (int32_t)c->T1;
    const int32_t var2 = (((d * d) >> 12) * (int32_t)c->T3) >> 14;
    const int32_t tf = var1 + var2;
    if (t_fine != NULL) {
        *t_fine = tf;
    }
    return ((tf * 5) + 128) >> 8;
}

uint32_t bme280_comp_press(const bme280_calib_t *c, int32_t adc_P, int32_t t_fine)
{
    /* Right shifts of negative values are arithmetic with GCC and Clang
     * (implementation-defined in C11), which is what the datasheet formula
     * assumes; left shifts of values that may be negative are written as
     * multiplications, which C defines. */
    int64_t var1 = (int64_t)t_fine - 128000;
    int64_t var2 = var1 * var1 * (int64_t)c->P6;
    var2 = var2 + ((var1 * (int64_t)c->P5) * 131072);
    var2 = var2 + ((int64_t)c->P4 * 34359738368LL);
    var1 = ((var1 * var1 * (int64_t)c->P3) >> 8) + ((var1 * (int64_t)c->P2) * 4096);
    var1 = ((140737488355328LL + var1) * (int64_t)c->P1) >> 33;
    if (var1 == 0) {
        return 0U; /* avoid division by zero */
    }
    int64_t p = 1048576 - (int64_t)adc_P;
    p = (((p * 2147483648LL) - var2) * 3125) / var1;
    var1 = ((int64_t)c->P9 * (p >> 13) * (p >> 13)) >> 25;
    var2 = ((int64_t)c->P8 * p) >> 19;
    p = ((p + var1 + var2) >> 8) + ((int64_t)c->P7 * 16);
    return (uint32_t)p;
}

uint32_t bme280_comp_hum(const bme280_calib_t *c, int32_t adc_H, int32_t t_fine)
{
    int32_t v = t_fine - 76800;
    const int32_t a = ((adc_H * 16384) - ((int32_t)c->H4 * 1048576) - ((int32_t)c->H5 * v) + 16384) >> 15;
    const int32_t b = ((((((v * (int32_t)c->H6) >> 10) * (((v * (int32_t)c->H3) >> 11) + 32768)) >> 10) +
                        2097152) *
                           (int32_t)c->H2 +
                       8192) >>
                      14;
    v = a * b;
    v = v - (((((v >> 15) * (v >> 15)) >> 7) * (int32_t)c->H1) >> 4);
    if (v < 0) {
        v = 0;
    }
    if (v > 419430400) {
        v = 419430400;
    }
    return (uint32_t)(v >> 12);
}

bm_err_t bme280_parse_raw(const uint8_t d[8], int32_t *adc_P, int32_t *adc_T, int32_t *adc_H)
{
    *adc_P = (int32_t)(((uint32_t)d[0] << 12) | ((uint32_t)d[1] << 4) | ((uint32_t)d[2] >> 4));
    *adc_T = (int32_t)(((uint32_t)d[3] << 12) | ((uint32_t)d[4] << 4) | ((uint32_t)d[5] >> 4));
    *adc_H = (int32_t)(((uint32_t)d[6] << 8) | (uint32_t)d[7]);
    if ((*adc_P == BME280_SKIP_20) || (*adc_T == BME280_SKIP_20) || (*adc_H == BME280_SKIP_16)) {
        return BM_ERR_STATE;
    }
    return BM_OK;
}

static bm_err_t wr(bme280_t *dev, uint8_t reg, uint8_t v)
{
    return dev->bus->write_reg(dev->bus->ctx, reg, v);
}

static bm_err_t rd(bme280_t *dev, uint8_t reg, uint8_t *out, size_t n)
{
    return dev->bus->read_regs(dev->bus->ctx, reg, out, n);
}

bm_err_t bme280_init(bme280_t *dev, const bme280_bus_t *bus, uint8_t addr7)
{
    if ((dev == NULL) || (bus == NULL)) {
        return BM_ERR_BADARG;
    }
    memset(dev, 0, sizeof *dev);
    dev->bus = bus;
    dev->addr7 = addr7;
    uint8_t id = 0U;
    bm_err_t err = rd(dev, BME280_REG_CHIP_ID, &id, 1U);
    if (err != BM_OK) {
        return err;
    }
    if (id == BMP280_CHIP_ID) {
        dev->variant = BMP280_DETECTED;
        return BM_ERR_UNSUPPORTED;
    }
    if (id != BME280_CHIP_ID) {
        return BM_ERR_HW;
    }
    /* Soft reset, then wait for the NVM copy (status im_update, bit 0). */
    err = wr(dev, BME280_REG_RESET, BME280_RESET_CMD);
    if (err != BM_OK) {
        return err;
    }
    uint8_t st = 1U;
    for (uint32_t t = 0U; t < 10U; t++) {
        bus->delay_us(1000U);
        err = rd(dev, BME280_REG_STATUS, &st, 1U);
        if ((err == BM_OK) && ((st & 0x01U) == 0U)) {
            break;
        }
    }
    if ((st & 0x01U) != 0U) {
        return BM_ERR_TIMEOUT;
    }
    uint8_t c0[26];
    uint8_t c1[7];
    err = rd(dev, BME280_REG_CALIB0, c0, sizeof c0);
    if (err == BM_OK) {
        err = rd(dev, BME280_REG_CALIB1, c1, sizeof c1);
    }
    if (err != BM_OK) {
        return err;
    }
    bme280_unpack_calib(c0, c1, &dev->calib);
    dev->osrs_t = 1U;
    dev->osrs_p = 1U;
    dev->osrs_h = 1U;
    /* ctrl_hum before ctrl_meas: a ctrl_hum change takes effect only after a
     * ctrl_meas write (BM-BME-04). IIR filter off, sleep mode. */
    err = wr(dev, BME280_REG_CTRL_HUM, dev->osrs_h);
    if (err == BM_OK) {
        err = wr(dev, BME280_REG_CONFIG, 0x00U);
    }
    if (err == BM_OK) {
        err = wr(dev, BME280_REG_CTRL_MEAS, (uint8_t)((dev->osrs_t << 5) | (dev->osrs_p << 2)));
    }
    return err;
}

bm_err_t bme280_measure(bme280_t *dev, bme280_sample_t *out)
{
    /* Forced mode: one measurement, then back to sleep (BM-BME-05). */
    bm_err_t err = wr(dev, BME280_REG_CTRL_MEAS, (uint8_t)((dev->osrs_t << 5) | (dev->osrs_p << 2) | 0x01U));
    if (err != BM_OK) {
        return err;
    }
    dev->bus->delay_us(bme280_max_meas_time_us(dev->osrs_t, dev->osrs_p, dev->osrs_h));
    uint8_t d[8];
    err = rd(dev, BME280_REG_DATA, d, sizeof d); /* one burst: one measurement */
    if (err != BM_OK) {
        return err;
    }
    int32_t adc_P;
    int32_t adc_T;
    int32_t adc_H;
    err = bme280_parse_raw(d, &adc_P, &adc_T, &adc_H);
    if (err != BM_OK) {
        return err;
    }
    int32_t t_fine = 0;
    out->temp_c100 = bme280_comp_temp(&dev->calib, adc_T, &t_fine); /* temperature first: t_fine */
    out->press_q24_8 = bme280_comp_press(&dev->calib, adc_P, t_fine);
    out->hum_q22_10 = bme280_comp_hum(&dev->calib, adc_H, t_fine);
    return BM_OK;
}
