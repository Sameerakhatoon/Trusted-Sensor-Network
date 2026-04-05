/*
 * test_sensors.c - T-HOST-15 (biquad and decimator against the double
 * reference, vibration RMS) and T-HOST-16 (BME280 compensation against
 * Bosch's published example values, EMA and range checks); and T-HOST-21
 * (crash extension encode and decode).
 * @verifies FW-ACC-04 FW-ACC-05 FW-ENV-04 FW-ENV-05 FW-FLT-02 FW-FLT-06
 */
#include <math.h>
#include <string.h>

#include "crash_ext.h"
#include "golden_filters.h"
#include "sensors.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static double rel_err(double got, double want)
{
    double scale = fabs(want) > 1.0 ? fabs(want) : 1.0; /* near zero use absolute error */
    return fabs(got - want) / scale;
}

static void test_filter_matches_reference(void)
{
    acc_filter_t f;
    acc_filter_init(&f);
    int d = 0, r = 0;
    double worst = 0.0;
    for (int n = 0; n < GOLD_N; n++) {
        if (acc_filter_push(&f, gold_in[n][0], gold_in[n][1], gold_in[n][2])) {
            TEST_ASSERT_TRUE(d < GOLD_DEC);
            for (int k = 0; k < 3; k++) {
                double e = rel_err(f.out[k], gold_dec[d][k]);
                worst = e > worst ? e : worst;
            }
            d++;
        }
        if (f.rms_ready) {
            f.rms_ready = false;
            TEST_ASSERT_TRUE(rel_err(f.rms, gold_rms[r]) < 1e-4);
            TEST_ASSERT_EQUAL_UINT16(400, f.last_n);
            r++;
        }
    }
    TEST_ASSERT_EQUAL_INT(GOLD_DEC, d); /* 400 Hz -> 50 Hz */
    TEST_ASSERT_EQUAL_INT(GOLD_RMS, r);
    TEST_ASSERT_TRUE(worst < 1e-4);
}

static void test_lowpass_dc_gain_and_attenuation(void)
{
    acc_filter_t f;
    acc_filter_init(&f);
    for (int n = 0; n < 2000; n++) {
        (void)acc_filter_push(&f, 1000.0f, 0.0f, (float)(n % 2 ? 500 : -500)); /* 200 Hz on z */
    }
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 1000.0f, f.out[0]); /* unity gain at DC */
    TEST_ASSERT_TRUE(fabsf(f.out[2]) < 5.0f);          /* Nyquist tone removed */
}

/* BMP280/BME280 datasheet worked example (identical T and P formulas). */
static bme280_calib_t example(void)
{
    bme280_calib_t c = {.T1 = 27504, .T2 = 26435, .T3 = -1000, .P1 = 36477, .P2 = -10685,
                        .P3 = 3024, .P4 = 2855, .P5 = 140, .P6 = -7, .P7 = 15500,
                        .P8 = -14600, .P9 = 6000, .H1 = 75, .H2 = 362, .H3 = 0, .H4 = 313,
                        .H5 = 50, .H6 = 30};
    return c;
}

static void test_bme280_temperature_and_pressure(void)
{
    bme280_calib_t c = example();
    int32_t t_fine;
    TEST_ASSERT_EQUAL_INT32(2508, bme280_temp(&c, 519888, &t_fine)); /* 25.08 C */
    TEST_ASSERT_EQUAL_INT32(128422, t_fine);
    uint32_t p = bme280_press(&c, 415148, t_fine);
    TEST_ASSERT_UINT32_WITHIN(256u, 100653u * 256u, p); /* 100653 Pa within 1 Pa */
}

static void test_bme280_humidity_bounds(void)
{
    bme280_calib_t c = example();
    int32_t t_fine;
    (void)bme280_temp(&c, 519888, &t_fine);
    uint32_t prev = 0;
    for (int32_t adc = 20000; adc <= 40000; adc += 2000) {
        uint32_t h = bme280_hum(&c, adc, t_fine);
        TEST_ASSERT_TRUE(h <= 100u * 1024u); /* clamped to 100 %RH */
        TEST_ASSERT_TRUE(h >= prev);          /* monotonic in the raw value */
        prev = h;
    }
    TEST_ASSERT_EQUAL_UINT32(0, bme280_hum(&c, 0, t_fine));
}

static void test_calibration_parsing(void)
{
    uint8_t a[26] = {0x70, 0x6B, 0x43, 0x67, 0x18, 0xFC};
    uint8_t b[7] = {0x6A, 0x01, 0x00, 0x13, 0x2C, 0x03, 0x1E};
    a[25] = 0x4B;
    bme280_calib_t c;
    bme280_parse_calib(a, b, &c);
    TEST_ASSERT_EQUAL_UINT16(27504, c.T1);
    TEST_ASSERT_EQUAL_INT16(26435, c.T2);
    TEST_ASSERT_EQUAL_INT16(-1000, c.T3);
    TEST_ASSERT_EQUAL_UINT8(75, c.H1);
    TEST_ASSERT_EQUAL_INT16(362, c.H2);
    TEST_ASSERT_EQUAL_INT16(0x13 * 16 + 0xC, c.H4); /* 0xE4 << 4 | 0xE5 low nibble */
    TEST_ASSERT_EQUAL_INT16(0x03 * 16 + 0x2, c.H5); /* 0xE6 << 4 | 0xE5 high nibble */
    TEST_ASSERT_EQUAL_INT8(30, c.H6);
}

static void test_env_ema_and_range(void)
{
    env_filter_t f = {0};
    TEST_ASSERT_TRUE(env_filter_push(&f, 20.0f, 50.0f, 100000.0f));
    TEST_ASSERT_TRUE(env_filter_push(&f, 30.0f, 50.0f, 100000.0f));
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 22.0f, f.t_c); /* alpha 0.2 */
    env_filter_t g = {0};
    TEST_ASSERT_FALSE(env_filter_push(&g, 90.0f, 50.0f, 100000.0f));
    env_filter_t h = {0};
    TEST_ASSERT_FALSE(env_filter_push(&h, 20.0f, 50.0f, 20000.0f));
    /* found in Renode: a zero-pressure first reading must not prime the
     * average, or the value lags for seconds after the sensor settles */
    TEST_ASSERT_FALSE(h.primed);
    TEST_ASSERT_TRUE(env_filter_push(&h, 20.0f, 50.0f, 101325.0f));
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 101325.0f, h.p_pa);
}

/* ---- T-HOST-21 ------------------------------------------------------------ */
static void test_crash_extension_round_trip(void)
{
    crash_ext_t x = {.fault_class = 6, .handler_mode = false, .cur_trace = 3,
                     .exc_return = 0xFFFFFFEDu, .stack_lo = 0x10000400u,
                     .stack_hi = 0x10000C00u, .sp = 0x10000420u, .hwm_words = 7, .ntasks = 9};
    strcpy(x.cur_name, "acc_task");
    for (uint8_t i = 0; i < 9; i++) {
        x.tasks[i] = (crash_task_t){i, (uint8_t)(i % 4), (uint8_t)(11 - i), (uint8_t)(10 * i)};
    }
    uint8_t buf[CRASH_EXT_SIZE];
    crash_ext_encode(&x, buf);
    crash_ext_t y;
    TEST_ASSERT_TRUE(crash_ext_decode(buf, &y));
    TEST_ASSERT_EQUAL_STRING("acc_task", y.cur_name);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFEDu, y.exc_return);
    TEST_ASSERT_EQUAL_UINT8(9, y.ntasks);
    TEST_ASSERT_EQUAL_UINT8(80, y.tasks[8].margin_pct);
    buf[40] ^= 1u; /* damage: rejected, so a bad extension never hides the base record */
    TEST_ASSERT_FALSE(crash_ext_decode(buf, &y));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_filter_matches_reference);
    RUN_TEST(test_lowpass_dc_gain_and_attenuation);
    RUN_TEST(test_bme280_temperature_and_pressure);
    RUN_TEST(test_bme280_humidity_bounds);
    RUN_TEST(test_calibration_parsing);
    RUN_TEST(test_env_ema_and_range);
    RUN_TEST(test_crash_extension_round_trip);
    return UNITY_END();
}
