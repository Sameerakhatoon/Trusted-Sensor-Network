/*
 * sensors.c - accelerometer filtering and BME280 compensation.
 *
 * Filter coefficients come from app/generated/filter_coeffs.h, written by
 * tools/filters/gen_filters.py with the bilinear transform of the analogue
 * Butterworth prototype (Q = 1/sqrt 2), the same reference that produces the
 * golden vectors (FW-ACC-05). The BME280 formulas follow the integer
 * compensation code in Bosch's BME280 datasheet, section 4.2.3 (temperature
 * in 0.01 C, pressure as Q24.8 Pa from the 64-bit path, humidity as Q22.10).
 */
#include "sensors.h"

#include <string.h>

#include "filter_coeffs.h"

static void set(biquad_t *b, const float c[5])
{
    b->b0 = c[0];
    b->b1 = c[1];
    b->b2 = c[2];
    b->a1 = c[3];
    b->a2 = c[4];
    b->z1 = 0.0f;
    b->z2 = 0.0f;
}

void acc_filter_init(acc_filter_t *f)
{
    memset(f, 0, sizeof *f);
    static const float lp[5] = {FILT_LP_B0, FILT_LP_B1, FILT_LP_B2, FILT_LP_A1, FILT_LP_A2};
    static const float hp[5] = {FILT_HP_B0, FILT_HP_B1, FILT_HP_B2, FILT_HP_A1, FILT_HP_A2};
    for (int i = 0; i < 3; i++) {
        set(&f->lp[i], lp);
    }
    set(&f->hp, hp);
    f->window = FILT_FS_HZ; /* 1 s of samples */
}

bool acc_filter_push(acc_filter_t *f, float x, float y, float z)
{
    float fx = biquad_step(&f->lp[0], x);
    float fy = biquad_step(&f->lp[1], y);
    float fz = biquad_step(&f->lp[2], z);
    float mag = __builtin_sqrtf(x * x + y * y + z * z);
    float v = biquad_step(&f->hp, mag);
    f->sum_sq += (double)v * (double)v;
    float av = v < 0.0f ? -v : v;
    if (av > f->peak) {
        f->peak = av;
    }
    if (++f->n >= f->window) {
        f->rms = __builtin_sqrtf((float)(f->sum_sq / f->n));
        f->last_peak = f->peak;
        f->last_n = f->n;
        f->rms_ready = true;
        f->sum_sq = 0.0;
        f->peak = 0.0f;
        f->n = 0;
    }
    if (++f->phase < FILT_DECIMATE) {
        return false;
    }
    f->phase = 0;
    f->out[0] = fx;
    f->out[1] = fy;
    f->out[2] = fz;
    return true;
}

/* ---- BME280 ----------------------------------------------------------- */

static uint16_t u16le(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static int16_t s16le(const uint8_t *p) { return (int16_t)u16le(p); }

void bme280_parse_calib(const uint8_t a[26], const uint8_t b[7], bme280_calib_t *c)
{
    c->T1 = u16le(&a[0]);
    c->T2 = s16le(&a[2]);
    c->T3 = s16le(&a[4]);
    c->P1 = u16le(&a[6]);
    c->P2 = s16le(&a[8]);
    c->P3 = s16le(&a[10]);
    c->P4 = s16le(&a[12]);
    c->P5 = s16le(&a[14]);
    c->P6 = s16le(&a[16]);
    c->P7 = s16le(&a[18]);
    c->P8 = s16le(&a[20]);
    c->P9 = s16le(&a[22]);
    c->H1 = a[25];
    c->H2 = s16le(&b[0]);
    c->H3 = b[2];
    c->H4 = (int16_t)(((int16_t)(int8_t)b[3] * 16) | (b[4] & 0x0F)); /* 0xE4[7:0] 0xE5[3:0] */
    c->H5 = (int16_t)(((int16_t)(int8_t)b[5] * 16) | (b[4] >> 4));   /* 0xE6[7:0] 0xE5[7:4] */
    c->H6 = (int8_t)b[6];
}

int32_t bme280_temp(const bme280_calib_t *c, int32_t adc_t, int32_t *t_fine)
{
    int32_t var1 = ((((adc_t >> 3) - ((int32_t)c->T1 << 1))) * ((int32_t)c->T2)) >> 11;
    int32_t d = (adc_t >> 4) - (int32_t)c->T1;
    int32_t var2 = (((d * d) >> 12) * ((int32_t)c->T3)) >> 14;
    *t_fine = var1 + var2;
    return (*t_fine * 5 + 128) >> 8;
}

uint32_t bme280_press(const bme280_calib_t *c, int32_t adc_p, int32_t t_fine)
{
    int64_t var1 = (int64_t)t_fine - 128000;
    int64_t var2 = var1 * var1 * (int64_t)c->P6;
    var2 = var2 + ((var1 * (int64_t)c->P5) * 131072);
    var2 = var2 + ((int64_t)c->P4 * 34359738368LL);
    var1 = ((var1 * var1 * (int64_t)c->P3) / 256) + ((var1 * (int64_t)c->P2) * 4096);
    var1 = ((((int64_t)1) * 140737488355328LL + var1) * (int64_t)c->P1) / 8589934592LL;
    if (var1 == 0) {
        return 0u; /* avoid a division by zero */
    }
    int64_t p = 1048576 - adc_p;
    p = (((p * 2147483648LL) - var2) * 3125) / var1;
    var1 = ((int64_t)c->P9 * (p / 8192) * (p / 8192)) / 33554432;
    var2 = ((int64_t)c->P8 * p) / 524288;
    p = ((p + var1 + var2) / 256) + ((int64_t)c->P7 * 16);
    return (uint32_t)p;
}

uint32_t bme280_hum(const bme280_calib_t *c, int32_t adc_h, int32_t t_fine)
{
    int32_t v = t_fine - 76800;
    /* Kept in the shape of the datasheet's code (section 4.2.3) so the two
     * can be compared term by term; clang-format would split it by operator
     * precedence instead. */
    /* clang-format off */
    v = (((((adc_h << 14) - (((int32_t)c->H4) << 20) - (((int32_t)c->H5) * v)) + 16384) >> 15) *
         (((((((v * ((int32_t)c->H6)) >> 10) * (((v * ((int32_t)c->H3)) >> 11) + 32768)) >> 10) +
            2097152) * ((int32_t)c->H2) + 8192) >> 14));
    /* clang-format on */
    v = v - (((((v >> 15) * (v >> 15)) >> 7) * ((int32_t)c->H1)) >> 4);
    v = v < 0 ? 0 : v;
    v = v > 419430400 ? 419430400 : v;
    return (uint32_t)(v >> 12);
}

static bool env_in_range(float t_c, float rh, float p_pa)
{
    return t_c >= -40.0f && t_c <= 85.0f && rh >= 0.0f && rh <= 100.0f && p_pa >= 30000.0f &&
           p_pa <= 110000.0f;
}

bool env_filter_push(env_filter_t *f, float t_c, float rh, float p_pa)
{
    if (!f->primed && !env_in_range(t_c, rh, p_pa)) {
        f->valid = false; /* never prime the average from an implausible sample */
        return false;
    }
    if (!f->primed) {
        f->t_c = t_c;
        f->rh = rh;
        f->p_pa = p_pa;
        f->primed = true;
    } else {
        f->t_c += 0.2f * (t_c - f->t_c);
        f->rh += 0.2f * (rh - f->rh);
        f->p_pa += 0.2f * (p_pa - f->p_pa);
    }
    f->valid = env_in_range(f->t_c, f->rh, f->p_pa);
    return f->valid;
}
