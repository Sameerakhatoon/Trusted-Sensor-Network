/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_acc.h"

#include <string.h>

static const bm_acc_bus_t *s_bus;
static bm_acc_type_t s_type;
static bm_acc_cb_t s_cb;
static void *s_cb_ctx;
static bm_acc_stats_t s_stats;
static uint32_t s_last_sample_ms;
static bool s_drdy_enabled;
static uint8_t s_burst_tx[7];
static uint8_t s_burst_rx[7];

void bm_acc_set_bus(const bm_acc_bus_t *bus)
{
    s_bus = bus;
}

bm_acc_type_t bm_acc_type(void)
{
    return s_type;
}

int16_t bm_acc_lis3dsh_mg(int16_t raw)
{
    /* 0.06 mg/digit: mg = raw * 6 / 100, rounded toward zero. */
    return (int16_t)(((int32_t)raw * 6) / 100);
}

int16_t bm_acc_lis302dl_mg(int8_t raw)
{
    return (int16_t)((int32_t)raw * 18);
}

static bm_err_t write_reg(uint8_t reg, uint8_t v)
{
    const uint8_t tx[2] = {reg, v};
    uint8_t rx[2];
    return s_bus->xfer(tx, rx, 2U);
}

static bm_err_t read_regs(uint8_t reg, uint8_t *out, size_t n)
{
    uint8_t tx[8] = {0};
    uint8_t rx[8];
    if (n > 7U) {
        return BM_ERR_BADARG;
    }
    tx[0] = (uint8_t)(BM_ACC_READ | reg);
    const bm_err_t err = s_bus->xfer(tx, rx, n + 1U);
    if (err == BM_OK) {
        (void)memcpy(out, &rx[1], n);
    } else {
        s_stats.bus_errors++;
    }
    return err;
}

/* ---- LIS3DSH ---- */

static bm_err_t lis3dsh_init(uint16_t odr_hz, uint8_t range_g)
{
    if ((odr_hz != 100U) || (range_g != 2U)) {
        return BM_ERR_BADARG; /* only the configuration BM-ACC-03 asks for */
    }
    /* ODR 100 Hz (0110), BDU, Z, Y, X enabled. */
    bm_err_t err = write_reg(LIS3DSH_CTRL_REG4, 0x6FU);
    if (err == BM_OK) {
        err = write_reg(LIS3DSH_CTRL_REG5, 0x00U); /* +/-2 g, 800 Hz anti-alias */
    }
    if (err == BM_OK) {
        err = write_reg(LIS3DSH_CTRL_REG6, 0x10U); /* ADD_INC: address auto-increment */
    }
    return err;
}

static void lis3dsh_convert(const uint8_t *b, int16_t out[3])
{
    for (uint32_t i = 0U; i < 3U; i++) {
        const int16_t raw = (int16_t)((uint16_t)b[2U * i] | ((uint16_t)b[(2U * i) + 1U] << 8));
        out[i] = bm_acc_lis3dsh_mg(raw);
    }
}

static bm_err_t lis3dsh_read(int16_t out[3])
{
    uint8_t b[6];
    const bm_err_t err = read_regs(LIS3DSH_OUT_X_L, b, 6U);
    if (err == BM_OK) {
        lis3dsh_convert(b, out);
    }
    return err;
}

static bm_err_t lis3dsh_drdy(bm_acc_cb_t cb, void *ctx)
{
    s_cb = cb;
    s_cb_ctx = ctx;
    s_drdy_enabled = true;
    /* DR_EN, IEA (active high), INT1_EN: data ready on INT1 (PE0). */
    return write_reg(LIS3DSH_CTRL_REG3, 0xC8U);
}

static bm_err_t lis3dsh_wake(uint16_t threshold_mg)
{
    /* State machine 1 as a simple threshold detector on INT2 (PE1): wait
     * for any axis above THRS1, then output an interrupt and restart. The
     * program follows the LIS3DSH application note's wake-up example; check
     * the opcodes against AN3393 on hardware (HIL-PWR-03). THRS1 LSB at
     * +/-2 g is 16 mg. */
    const uint8_t thr = (uint8_t)((threshold_mg / 16U) > 0x7FU ? 0x7FU : (threshold_mg / 16U));
    bm_err_t err = write_reg(LIS3DSH_THRS1_1, thr);
    if (err == BM_OK) {
        err = write_reg(LIS3DSH_ST1_1, 0x05U); /* GNTH1: any axis greater than THRS1 */
    }
    if (err == BM_OK) {
        err = write_reg((uint8_t)(LIS3DSH_ST1_1 + 1U), 0x11U); /* CONT: interrupt and restart */
    }
    if (err == BM_OK) {
        err = write_reg(LIS3DSH_MASK1_B, 0xFCU); /* +X -X +Y -Y +Z -Z */
    }
    if (err == BM_OK) {
        err = write_reg(LIS3DSH_MASK1_A, 0xFCU);
    }
    if (err == BM_OK) {
        err = write_reg(LIS3DSH_SETT1, 0x01U); /* SITR */
    }
    if (err == BM_OK) {
        err = write_reg(LIS3DSH_CTRL_REG1, 0x09U); /* SM1_PIN (INT2), SM1_EN */
    }
    if (err == BM_OK) {
        err = write_reg(LIS3DSH_CTRL_REG3, 0x58U | (s_drdy_enabled ? 0x80U : 0U)); /* IEA, IEL, INT2_EN, INT1_EN */
    }
    return err;
}

static const acc_ops_t s_lis3dsh = {lis3dsh_init, lis3dsh_read, lis3dsh_drdy, lis3dsh_wake, "LIS3DSH"};

/* ---- LIS302DL ---- */

static bm_err_t lis302dl_init(uint16_t odr_hz, uint8_t range_g)
{
    if ((odr_hz != 100U) || (range_g != 2U)) {
        return BM_ERR_BADARG;
    }
    /* DR = 0 (100 Hz), PD = 1 (active), FS = 0 (+/-2.3 g), X Y Z enabled. */
    return write_reg(LIS302DL_CTRL_REG1, 0x47U);
}

static bm_err_t lis302dl_read(int16_t out[3])
{
    uint8_t b[6];
    /* LIS302DL auto-increments only with the MS bit (bit 6) in the address. */
    const bm_err_t err = read_regs((uint8_t)(BM_ACC_LIS302DL_MULTI | 0x28U), b, 6U);
    if (err == BM_OK) {
        out[0] = bm_acc_lis302dl_mg((int8_t)b[1]);
        out[1] = bm_acc_lis302dl_mg((int8_t)b[3]);
        out[2] = bm_acc_lis302dl_mg((int8_t)b[5]);
    }
    return err;
}

static bm_err_t lis302dl_drdy(bm_acc_cb_t cb, void *ctx)
{
    s_cb = cb;
    s_cb_ctx = ctx;
    s_drdy_enabled = true;
    return write_reg(LIS302DL_CTRL_REG3, 0x04U); /* I1CFG = 100: data ready on INT1 */
}

static bm_err_t lis302dl_wake(uint16_t threshold_mg)
{
    const uint8_t thr = (uint8_t)((threshold_mg / 18U) > 0x7FU ? 0x7FU : (threshold_mg / 18U));
    bm_err_t err = write_reg(LIS302DL_FF_WU_THS_1, thr);
    if (err == BM_OK) {
        err = write_reg(LIS302DL_FF_WU_DUR_1, 0x00U);
    }
    if (err == BM_OK) {
        err = write_reg(LIS302DL_FF_WU_CFG_1, 0x2AU); /* XHIE, YHIE, ZHIE, OR combination */
    }
    if (err == BM_OK) {
        err = write_reg(LIS302DL_CTRL_REG3, (uint8_t)(0x08U | (s_drdy_enabled ? 0x04U : 0U))); /* FF_WU_1 on INT2 */
    }
    return err;
}

static const acc_ops_t s_lis302dl = {lis302dl_init, lis302dl_read, lis302dl_drdy, lis302dl_wake, "LIS302DL"};

const acc_ops_t *bm_acc_probe(uint8_t *raw_id)
{
    uint8_t id = 0U;
    s_type = BM_ACC_NONE;
    if ((s_bus == NULL) || (read_regs(BM_ACC_REG_WHO_AM_I, &id, 1U) != BM_OK)) {
        return NULL;
    }
    s_stats.who_am_i = id;
    if (raw_id != NULL) {
        *raw_id = id;
    }
    if (id == 0x3FU) {
        s_type = BM_ACC_LIS3DSH;
        return &s_lis3dsh;
    }
    if (id == 0x3BU) {
        s_type = BM_ACC_LIS302DL;
        return &s_lis302dl;
    }
    s_type = BM_ACC_UNKNOWN; /* ACC_UNKNOWN: logged by the caller with the raw ID */
    return NULL;
}

static void burst_done(bm_err_t st, void *ctx)
{
    (void)ctx;
    if (st != BM_OK) {
        s_stats.bus_errors++;
        return;
    }
    int16_t mg[3];
    if (s_type == BM_ACC_LIS3DSH) {
        lis3dsh_convert(&s_burst_rx[1], mg);
    } else {
        mg[0] = bm_acc_lis302dl_mg((int8_t)s_burst_rx[2]);
        mg[1] = bm_acc_lis302dl_mg((int8_t)s_burst_rx[4]);
        mg[2] = bm_acc_lis302dl_mg((int8_t)s_burst_rx[6]);
    }
    s_stats.samples++;
    if (s_cb != NULL) {
        s_cb(mg, s_cb_ctx);
    }
}

void bm_acc_on_drdy(void)
{
    if ((s_bus == NULL) || (s_type == BM_ACC_NONE) || (s_type == BM_ACC_UNKNOWN)) {
        return;
    }
    (void)memset(s_burst_tx, 0, sizeof s_burst_tx);
    s_burst_tx[0] = (s_type == BM_ACC_LIS3DSH) ? (uint8_t)(BM_ACC_READ | LIS3DSH_OUT_X_L)
                                               : (uint8_t)(BM_ACC_READ | BM_ACC_LIS302DL_MULTI | 0x28U);
    if (s_bus->xfer_async != NULL) {
        if (s_bus->xfer_async(s_burst_tx, s_burst_rx, sizeof s_burst_tx, burst_done, NULL) != BM_OK) {
            s_stats.bus_errors++;
        }
    } else {
        burst_done(s_bus->xfer(s_burst_tx, s_burst_rx, sizeof s_burst_tx), NULL);
    }
}

void bm_acc_poll(uint32_t now_ms)
{
    static uint32_t last_count;
    if (!s_drdy_enabled) {
        return;
    }
    if (s_stats.samples != last_count) {
        last_count = s_stats.samples;
        s_last_sample_ms = now_ms;
        return;
    }
    if ((now_ms - s_last_sample_ms) >= 50U) {
        /* Data ready stuck high on an edge-triggered line: reading the
         * outputs clears it so the next edge can come (section 6.12). */
        s_stats.drdy_stalls++;
        s_last_sample_ms = now_ms;
        bm_acc_on_drdy();
    }
}

void bm_acc_get_stats(bm_acc_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}
