/* SPDX-License-Identifier: Apache-2.0 */
/* UT-BME-01 to UT-BME-06: the BME280 driver against a fake register bus,
 * calibration unpacking, the integer compensation against the BMP280
 * worked example and a double-precision reference written from the BME280
 * datasheet floating-point formulas, skipped-measurement rejection, bus
 * errors and the limits of the compensation helpers. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "bme280.h"

/* ---- fake bus: a register file plus a write log ---- */
static uint8_t s_regs[256];
static uint8_t s_wlog_reg[64];
static uint8_t s_wlog_val[64];
static size_t s_wlog_n;
static int s_status_busy_reads;
static bool s_never_ready;
static size_t s_ops;        /* bus transactions so far */
static size_t s_fail_at;    /* this transaction NACKs (SIZE_MAX: none) */
static bool s_status_fails; /* every status register read NACKs */

static bm_err_t fake_wr(void *ctx, uint8_t reg, uint8_t v)
{
    (void)ctx;
    if (s_ops++ == s_fail_at) {
        return BM_ERR_NACK;
    }
    if (s_wlog_n < sizeof s_wlog_reg) {
        s_wlog_reg[s_wlog_n] = reg;
        s_wlog_val[s_wlog_n] = v;
        s_wlog_n++;
    }
    s_regs[reg] = v;
    if ((reg == BME280_REG_RESET) && (v == BME280_RESET_CMD)) {
        s_status_busy_reads = 2; /* NVM copy in progress for two polls */
    }
    return BM_OK;
}

static bm_err_t fake_rd(void *ctx, uint8_t reg, uint8_t *out, size_t n)
{
    (void)ctx;
    if ((s_ops++ == s_fail_at) || (s_status_fails && (reg == BME280_REG_STATUS))) {
        return BM_ERR_NACK;
    }
    for (size_t i = 0; i < n; i++) {
        const uint8_t r = (uint8_t)(reg + i);
        if (r == BME280_REG_STATUS) {
            out[i] = ((s_status_busy_reads > 0) || s_never_ready) ? 0x01U : 0x00U;
            if (s_status_busy_reads > 0) {
                s_status_busy_reads--;
            }
        } else {
            out[i] = s_regs[r];
        }
    }
    return BM_OK;
}

static uint32_t s_delay_total;
static void fake_delay(uint32_t us)
{
    s_delay_total += us;
}

static const bme280_bus_t s_bus = {fake_wr, fake_rd, fake_delay, NULL};

/* BMP280 datasheet worked example calibration (section 3.12), plus a
 * plausible humidity set. */
static const bme280_calib_t s_cal = {27504U, 26435,  -1000, 36477U, -10685, 3024, 2855, 140, -7,
                                     15500,  -14600, 6000,  75U,    362,    0U,   313,  50,  30};

void setUp(void)
{
    memset(s_regs, 0, sizeof s_regs);
    s_wlog_n = 0U;
    s_status_busy_reads = 0;
    s_never_ready = false;
    s_delay_total = 0U;
    s_ops = 0U;
    s_fail_at = SIZE_MAX;
    s_status_fails = false;
}

void tearDown(void)
{
}

static size_t wlog_index(uint8_t reg)
{
    for (size_t i = 0; i < s_wlog_n; i++) {
        if (s_wlog_reg[i] == reg) {
            return i;
        }
    }
    return (size_t)-1;
}

/* UT-BME-01: chip ID, reset, im_update wait, ctrl_hum before ctrl_meas. */
static void test_UT_BME_01_init_sequence(void)
{
    bme280_t dev;
    s_regs[BME280_REG_CHIP_ID] = 0x60U;
    TEST_ASSERT_EQUAL(BM_OK, bme280_init(&dev, &s_bus, 0x76U));
    TEST_ASSERT_EQUAL(BME280_DETECTED, dev.variant);
    TEST_ASSERT_EQUAL_UINT8(BME280_REG_RESET, s_wlog_reg[0]);
    TEST_ASSERT_EQUAL_HEX8(0xB6U, s_wlog_val[0]);
    TEST_ASSERT_EQUAL(0, s_status_busy_reads); /* waited until im_update cleared */
    const size_t hum = wlog_index(BME280_REG_CTRL_HUM);
    const size_t meas = wlog_index(BME280_REG_CTRL_MEAS);
    TEST_ASSERT_TRUE(hum < meas);
    TEST_ASSERT_EQUAL_HEX8(0x01U, s_wlog_val[hum]);
    TEST_ASSERT_EQUAL_HEX8(0x24U, s_wlog_val[meas]); /* osrs_t x1, osrs_p x1, sleep */

    setUp();
    s_regs[BME280_REG_CHIP_ID] = 0x58U;
    TEST_ASSERT_EQUAL(BM_ERR_UNSUPPORTED, bme280_init(&dev, &s_bus, 0x76U));
    TEST_ASSERT_EQUAL(BMP280_DETECTED, dev.variant);
    TEST_ASSERT_EQUAL(0U, s_wlog_n); /* nothing written to a BMP280 */

    setUp();
    s_regs[BME280_REG_CHIP_ID] = 0x55U;
    TEST_ASSERT_EQUAL(BM_ERR_HW, bme280_init(&dev, &s_bus, 0x76U));

    setUp();
    s_regs[BME280_REG_CHIP_ID] = 0x60U;
    s_never_ready = true; /* NVM copy never ends: bounded */
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bme280_init(&dev, &s_bus, 0x76U));
}

/* UT-BME-02: calibration unpacking, including dig_H4 and dig_H5 sharing
 * 0xE5 as 4-bit halves, and sign extension. */
static void test_UT_BME_02_calibration(void)
{
    uint8_t c0[26];
    uint8_t c1[7];
    for (int i = 0; i < 26; i++) {
        c0[i] = (uint8_t)(0x10 + i);
    }
    c0[0] = 0x70;
    c0[1] = 0x6B; /* T1 = 0x6B70 = 27504 */
    c0[2] = 0x43;
    c0[3] = 0x67; /* T2 = 26435 */
    c0[4] = 0x18;
    c0[5] = 0xFC;  /* T3 = -1000 */
    c0[25] = 0x4B; /* H1 = 75 */
    c1[0] = 0x6A;
    c1[1] = 0x01; /* H2 = 362 */
    c1[2] = 0x00; /* H3 */
    c1[3] = 0x13; /* E4: H4 bits 11:4 */
    c1[4] = 0x29; /* E5: H5 low nibble 2 (upper), H4 low nibble 9 */
    c1[5] = 0x03; /* E6: H5 bits 11:4 */
    c1[6] = 0x1E; /* H6 = 30 */
    bme280_calib_t c;
    bme280_unpack_calib(c0, c1, &c);
    TEST_ASSERT_EQUAL_UINT16(27504U, c.T1);
    TEST_ASSERT_EQUAL_INT16(26435, c.T2);
    TEST_ASSERT_EQUAL_INT16(-1000, c.T3);
    TEST_ASSERT_EQUAL_UINT8(75U, c.H1);
    TEST_ASSERT_EQUAL_INT16(362, c.H2);
    TEST_ASSERT_EQUAL_INT16(0x139, c.H4); /* 0x13 << 4 | 0x9 = 313 */
    TEST_ASSERT_EQUAL_INT16(0x032, c.H5); /* 0x03 << 4 | 0x2 = 50 */
    TEST_ASSERT_EQUAL_INT8(30, c.H6);
    /* negative 12-bit values: E4 = 0xF0, E5 = 0xF8 -> H4 = 0xF08 (-248);
     * E6 = 0xFF -> H5 = 0xFFF (-1) */
    c1[3] = 0xF0;
    c1[4] = 0xF8;
    c1[5] = 0xFF;
    c1[6] = 0xF6; /* H6 = -10 */
    bme280_unpack_calib(c0, c1, &c);
    TEST_ASSERT_EQUAL_INT16(-248, c.H4);
    TEST_ASSERT_EQUAL_INT16(-1, c.H5);
    TEST_ASSERT_EQUAL_INT8(-10, c.H6);
}

/* Double-precision reference from the BME280 datasheet formulas. */
static double ref_temp(const bme280_calib_t *c, int32_t adc_T, double *t_fine)
{
    const double v1 = ((double)adc_T / 16384.0 - (double)c->T1 / 1024.0) * (double)c->T2;
    const double d = (double)adc_T / 131072.0 - (double)c->T1 / 8192.0;
    const double v2 = d * d * (double)c->T3;
    *t_fine = v1 + v2;
    return (v1 + v2) / 5120.0;
}

static double ref_press(const bme280_calib_t *c, int32_t adc_P, double t_fine)
{
    double v1 = t_fine / 2.0 - 64000.0;
    double v2 = v1 * v1 * (double)c->P6 / 32768.0;
    v2 = v2 + v1 * (double)c->P5 * 2.0;
    v2 = v2 / 4.0 + (double)c->P4 * 65536.0;
    v1 = ((double)c->P3 * v1 * v1 / 524288.0 + (double)c->P2 * v1) / 524288.0;
    v1 = (1.0 + v1 / 32768.0) * (double)c->P1;
    if (v1 == 0.0) {
        return 0.0;
    }
    double p = 1048576.0 - (double)adc_P;
    p = (p - v2 / 4096.0) * 6250.0 / v1;
    v1 = (double)c->P9 * p * p / 2147483648.0;
    v2 = p * (double)c->P8 / 32768.0;
    return p + (v1 + v2 + (double)c->P7) / 16.0;
}

static double ref_hum(const bme280_calib_t *c, int32_t adc_H, double t_fine)
{
    double h = t_fine - 76800.0;
    h = ((double)adc_H - ((double)c->H4 * 64.0 + (double)c->H5 / 16384.0 * h)) *
        ((double)c->H2 / 65536.0 * (1.0 + (double)c->H6 / 67108864.0 * h * (1.0 + (double)c->H3 / 67108864.0 * h)));
    h = h * (1.0 - (double)c->H1 * h / 524288.0);
    if (h > 100.0) {
        h = 100.0;
    }
    if (h < 0.0) {
        h = 0.0;
    }
    return h;
}

/* UT-BME-03: the BMP280 worked example, then 1,000 random raw values per
 * quantity against the floating-point reference. */
static void test_UT_BME_03_compensation(void)
{
    int32_t t_fine = 0;
    /* BMP280 datasheet worked example: adc_T 519888 -> 25.08 degC,
     * t_fine 128422; adc_P 415148 -> 100653.27 Pa. */
    TEST_ASSERT_EQUAL_INT32(2508, bme280_comp_temp(&s_cal, 519888, &t_fine));
    TEST_ASSERT_EQUAL_INT32(128422, t_fine);
    const double p = (double)bme280_comp_press(&s_cal, 415148, t_fine) / 256.0;
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 100653.27, p);

    srand(280);
    for (int i = 0; i < 1000; i++) {
        const int32_t adc_T = 380000 + (rand() % 260000);
        const int32_t adc_P = 250000 + (rand() % 230000);
        const int32_t adc_H = 15000 + (rand() % 30000);
        double tf_ref = 0.0;
        const double t_ref = ref_temp(&s_cal, adc_T, &tf_ref);
        int32_t tf = 0;
        const double t = (double)bme280_comp_temp(&s_cal, adc_T, &tf) / 100.0;
        TEST_ASSERT_DOUBLE_WITHIN(0.01, t_ref, t);
        const double pr = (double)bme280_comp_press(&s_cal, adc_P, tf) / 256.0;
        TEST_ASSERT_DOUBLE_WITHIN(1.0, ref_press(&s_cal, adc_P, tf_ref), pr);
        const double hr = (double)bme280_comp_hum(&s_cal, adc_H, tf) / 1024.0;
        TEST_ASSERT_DOUBLE_WITHIN(0.1, ref_hum(&s_cal, adc_H, tf_ref), hr);
    }
    /* measurement time for x1, x1, x1: 1.25 + 2.3 + 2.875 + 2.875 ms */
    TEST_ASSERT_EQUAL_UINT32(9300U, bme280_max_meas_time_us(1U, 1U, 1U));
    TEST_ASSERT_EQUAL_UINT32(1250U + 2300U * 16U, bme280_max_meas_time_us(5U, 0U, 0U));
}

/* UT-BME-04: skipped measurements (0x80000, 0x8000) are rejected, and a
 * forced measurement waits the computed time and reads one burst. */
static void test_UT_BME_04_skipped(void)
{
    const uint8_t skip_p[8] = {0x80, 0x00, 0x00, 0x7E, 0xED, 0x00, 0x66, 0x00};
    const uint8_t skip_h[8] = {0x65, 0x5A, 0xC0, 0x7E, 0xED, 0x00, 0x80, 0x00};
    const uint8_t ok[8] = {0x65, 0x5A, 0xC0, 0x7E, 0xED, 0x00, 0x66, 0x00};
    int32_t p = 0;
    int32_t t = 0;
    int32_t h = 0;
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bme280_parse_raw(skip_p, &p, &t, &h));
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bme280_parse_raw(skip_h, &p, &t, &h));
    TEST_ASSERT_EQUAL(BM_OK, bme280_parse_raw(ok, &p, &t, &h));
    TEST_ASSERT_EQUAL_INT32(415148, p);
    TEST_ASSERT_EQUAL_INT32(519888, t);
    TEST_ASSERT_EQUAL_INT32(0x6600, h);

    bme280_t dev;
    s_regs[BME280_REG_CHIP_ID] = 0x60U;
    TEST_ASSERT_EQUAL(BM_OK, bme280_init(&dev, &s_bus, 0x76U));
    dev.calib = s_cal;
    memcpy(&s_regs[BME280_REG_DATA], ok, 8);
    s_delay_total = 0U;
    bme280_sample_t smp;
    TEST_ASSERT_EQUAL(BM_OK, bme280_measure(&dev, &smp));
    TEST_ASSERT_EQUAL_INT32(2508, smp.temp_c100);
    TEST_ASSERT_EQUAL_UINT32(9300U, s_delay_total);
    TEST_ASSERT_EQUAL_HEX8(0x25U, s_regs[BME280_REG_CTRL_MEAS]); /* forced mode */
    memcpy(&s_regs[BME280_REG_DATA], skip_p, 8);
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bme280_measure(&dev, &smp));
}

/* UT-BME-05 (BM-BME-01, BM-BME-02, BM-BME-04, BM-BME-05): a bus error at
 * any step of init or of a measurement is returned as it came, and nothing
 * after the failed step is written; a status read that fails is polled
 * again within the 10 ms bound and one that never succeeds times out;
 * missing arguments are refused before the bus is touched. Init's bus
 * transactions are: 0 chip ID, 1 reset, 2 to 4 status (busy, busy, ready),
 * 5 and 6 calibration, 7 ctrl_hum, 8 config, 9 ctrl_meas. */
static void test_UT_BME_05_bus_errors(void)
{
    bme280_t dev;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bme280_init(NULL, &s_bus, 0x76U));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bme280_init(&dev, NULL, 0x76U));
    TEST_ASSERT_EQUAL_size_t(0U, s_ops);

    const struct {
        size_t at;
        size_t writes; /* writes that reached the device before the failure */
    } fail[] = {{0U, 0U}, {1U, 0U}, {5U, 1U}, {6U, 1U}, {7U, 1U}, {8U, 2U}, {9U, 3U}};
    for (size_t i = 0; i < sizeof fail / sizeof fail[0]; i++) {
        setUp();
        s_regs[BME280_REG_CHIP_ID] = 0x60U;
        s_fail_at = fail[i].at;
        TEST_ASSERT_EQUAL_MESSAGE(BM_ERR_NACK, bme280_init(&dev, &s_bus, 0x76U), "error not passed on");
        TEST_ASSERT_EQUAL_size_t(fail[i].at + 1U, s_ops); /* stopped at the failure */
        TEST_ASSERT_EQUAL_size_t(fail[i].writes, s_wlog_n);
    }

    /* One failed status read is retried: one more 1 ms poll, then OK. */
    setUp();
    s_regs[BME280_REG_CHIP_ID] = 0x60U;
    s_fail_at = 2U;
    TEST_ASSERT_EQUAL(BM_OK, bme280_init(&dev, &s_bus, 0x76U));
    TEST_ASSERT_EQUAL_UINT32(4000U, s_delay_total);
    TEST_ASSERT_EQUAL_HEX8(0x24U, s_regs[BME280_REG_CTRL_MEAS]);

    /* Status never readable: ten polls, then a timeout, calibration unread. */
    setUp();
    s_regs[BME280_REG_CHIP_ID] = 0x60U;
    s_status_fails = true;
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bme280_init(&dev, &s_bus, 0x76U));
    TEST_ASSERT_EQUAL_UINT32(10000U, s_delay_total);
    TEST_ASSERT_EQUAL_size_t(12U, s_ops); /* ID, reset, 10 status reads */

    /* Measurement: the forced-mode write, then the burst read, can fail. */
    setUp();
    s_regs[BME280_REG_CHIP_ID] = 0x60U;
    TEST_ASSERT_EQUAL(BM_OK, bme280_init(&dev, &s_bus, 0x76U));
    bme280_sample_t smp = {1, 2U, 3U};
    s_fail_at = s_ops;
    s_delay_total = 0U;
    TEST_ASSERT_EQUAL(BM_ERR_NACK, bme280_measure(&dev, &smp));
    TEST_ASSERT_EQUAL_UINT32(0U, s_delay_total); /* no wait without a trigger */
    s_fail_at = s_ops + 1U;
    TEST_ASSERT_EQUAL(BM_ERR_NACK, bme280_measure(&dev, &smp));
    TEST_ASSERT_EQUAL_UINT32(9300U, s_delay_total);
    TEST_ASSERT_EQUAL_INT32(1, smp.temp_c100); /* untouched */
    /* A skipped temperature (0x80000) is rejected like the others. */
    const uint8_t skip_t[8] = {0x65, 0x5A, 0xC0, 0x80, 0x00, 0x00, 0x66, 0x00};
    memcpy(&s_regs[BME280_REG_DATA], skip_t, 8);
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bme280_measure(&dev, &smp));
    TEST_ASSERT_EQUAL_UINT32(2U, smp.press_q24_8);
}

/* UT-BME-06 (BM-BME-05, BM-BME-06): the limits of the pure helpers. The
 * measurement time adds nothing for a skipped or out-of-range
 * oversampling code; temperature works without a t_fine output; pressure
 * returns 0 instead of dividing by zero when dig_P1 is 0; humidity is
 * clamped to 0 and to 100 %RH (102400 in Q22.10). */
static void test_UT_BME_06_compensation_limits(void)
{
    TEST_ASSERT_EQUAL_UINT32(1250U, bme280_max_meas_time_us(0U, 0U, 0U));
    TEST_ASSERT_EQUAL_UINT32(1250U, bme280_max_meas_time_us(6U, 7U, 255U));
    /* x1, x2, x4: 1.25 + 2.3 + (4.6 + 0.575) + (9.2 + 0.575) ms */
    TEST_ASSERT_EQUAL_UINT32(18500U, bme280_max_meas_time_us(1U, 2U, 3U));
    TEST_ASSERT_EQUAL_UINT32(1250U + 2300U * 16U + 575U, bme280_max_meas_time_us(0U, 5U, 0U));
    TEST_ASSERT_EQUAL_UINT32(1250U + 2300U * 8U + 575U, bme280_max_meas_time_us(0U, 0U, 4U));

    TEST_ASSERT_EQUAL_INT32(2508, bme280_comp_temp(&s_cal, 519888, NULL));
    bme280_calib_t c = s_cal;
    c.P1 = 0U;
    TEST_ASSERT_EQUAL_UINT32(0U, bme280_comp_press(&c, 415148, 128422));
    TEST_ASSERT_EQUAL_UINT32(0U, bme280_comp_hum(&s_cal, 0, 128422));
    TEST_ASSERT_EQUAL_UINT32(102400U, bme280_comp_hum(&s_cal, 65535, 128422));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_BME_01_init_sequence);
    RUN_TEST(test_UT_BME_02_calibration);
    RUN_TEST(test_UT_BME_03_compensation);
    RUN_TEST(test_UT_BME_04_skipped);
    RUN_TEST(test_UT_BME_05_bus_errors);
    RUN_TEST(test_UT_BME_06_compensation_limits);
    return UNITY_END();
}
