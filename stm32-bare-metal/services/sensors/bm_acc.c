/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_acc.h"

#include <string.h>

/* LIS3DSH bit values (register comments in bm_acc.h). */
#define LIS3DSH_CTRL3_DR_EN   0x80U
#define LIS3DSH_CTRL3_IEA     0x40U
#define LIS3DSH_CTRL3_INT2_EN 0x10U
#define LIS3DSH_CTRL3_INT1_EN 0x08U
#define LIS3DSH_CTRL6_FIFO_EN 0x40U
#define LIS3DSH_CTRL6_WTM_EN  0x20U
#define LIS3DSH_CTRL6_ADD_INC 0x10U
#define LIS3DSH_CTRL6_P1_WTM  0x04U
#define LIS3DSH_FIFO_BYPASS   0x00U /* FMODE 000 */
#define LIS3DSH_FIFO_STREAM   0x40U /* FMODE 010 */
#define LIS3DSH_FIFO_SRC_WTM  0x80U
#define LIS3DSH_FIFO_SRC_OVRN 0x40U
#define LIS3DSH_FIFO_SRC_FSS  0x1FU /* unread samples (FSS4:0) */
/* Bursts chained after one INT1 edge while the FIFO stays at or above the
 * watermark (BM-ACC-07); bounds the work done in interrupt context. */
#define FIFO_DRAIN_MAX 4U

#define DRDY_BURST_LEN 7U /* address byte and OUT_X_L to OUT_Z_H */

/* What INT1 (PE0) carries; one source at a time (bm_acc.h). */
enum { INT1_OFF = 0U, INT1_DRDY = 1U, INT1_FIFO = 2U };

static const bm_acc_bus_t *s_bus;
static bm_acc_type_t s_type;
static bm_acc_cb_t s_cb;
static void *s_cb_ctx;
static bm_acc_stats_t s_stats;
static uint32_t s_last_sample_ms;
/* Read by the INT1 path and the burst completion. Written only from thread
 * context, set to INT1_OFF before any other FIFO or data-ready setting
 * changes and to the new mode after the part is configured. */
static volatile uint8_t s_int1;
static bool s_wake_on; /* LIS3DSH INT2 motion wake programmed */
static bool s_fifo_hw; /* LIS3DSH FIFO may be enabled in the part */
static uint16_t s_odr_hz = 100U;
static bm_acc_fifo_cb_t volatile s_fifo_cb;
static void *volatile s_fifo_ctx;
static volatile uint8_t s_wtm;
static volatile uint8_t s_drain_left;
static volatile bool s_rerun_due; /* the next INT1 entry continues a drain */
/* The burst in flight: the mode it was started for, its sample count and the
 * OVRN flag read at the watermark. */
static uint8_t s_burst_mode;
static uint8_t s_burst_n;
static uint8_t s_burst_ovrn;
/* One buffer pair for both bursts. The SPI driver copies through its own DMA
 * buffers (bm_spi.c), so these need not be in DMA-reachable RAM. */
static uint8_t s_burst_tx[BM_ACC_FIFO_BURST_MAX];
static uint8_t s_burst_rx[BM_ACC_FIFO_BURST_MAX];
static int16_t s_fifo_mg[BM_ACC_FIFO_WTM_MAX][3];
_Static_assert(sizeof s_burst_rx >= (1U + (6U * BM_ACC_FIFO_WTM_MAX)), "a full watermark burst fits the buffer");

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

/* CTRL_REG3 for an INT1 mode: IEA (active high) and INT1_EN as before this
 * mode existed, DR_EN only in data-ready mode, INT2_EN once the motion wake
 * is programmed. Data ready 0xC8, FIFO 0x48 (the FIFO watermark reaches INT1
 * through CTRL_REG6 P1_WTM instead). */
static uint8_t lis3dsh_ctrl3(uint8_t mode)
{
    uint8_t v = (uint8_t)(LIS3DSH_CTRL3_IEA | LIS3DSH_CTRL3_INT1_EN);
    if (mode == INT1_DRDY) {
        v |= LIS3DSH_CTRL3_DR_EN;
    }
    if (s_wake_on) {
        v |= LIS3DSH_CTRL3_INT2_EN;
    }
    return v;
}

/* CTRL_REG6: ADD_INC always (0x10); in FIFO mode also FIFO_EN, WTM_EN and
 * P1_WTM, the watermark interrupt on INT1 (0x74). Check WTM_EN against the
 * datasheet and AN3393: if it also limits the FIFO depth to the watermark,
 * an unserviced watermark overruns after watermark + 1 samples, not 32. */
static uint8_t lis3dsh_ctrl6(uint8_t mode)
{
    uint8_t v = LIS3DSH_CTRL6_ADD_INC;
    if (mode == INT1_FIFO) {
        v |= (uint8_t)(LIS3DSH_CTRL6_FIFO_EN | LIS3DSH_CTRL6_WTM_EN | LIS3DSH_CTRL6_P1_WTM);
    }
    return v;
}

static bm_err_t lis3dsh_init(uint16_t odr_hz, uint8_t range_g)
{
    uint8_t ctrl4;
    if ((odr_hz == 100U) && (range_g == 2U)) {
        ctrl4 = 0x6FU; /* ODR 0110 (100 Hz), BDU, Z, Y, X enabled (BM-ACC-03) */
    } else if ((odr_hz == 400U) && (range_g == 2U)) {
        ctrl4 = 0x7FU; /* ODR 0111 (400 Hz), BDU, Z, Y, X enabled (BM-ACC-07) */
    } else {
        return BM_ERR_BADARG; /* only the configurations BM-ACC-03 and BM-ACC-07 ask for */
    }
    bm_err_t err = write_reg(LIS3DSH_CTRL_REG4, ctrl4);
    if (err == BM_OK) {
        /* +/-2 g, 800 Hz anti-alias at both rates, as before 400 Hz existed. */
        err = write_reg(LIS3DSH_CTRL_REG5, 0x00U);
    }
    if (err == BM_OK) {
        /* ADD_INC: address auto-increment; the FIFO bits stay set in FIFO mode. */
        err = write_reg(LIS3DSH_CTRL_REG6, lis3dsh_ctrl6(s_int1));
    }
    if (err == BM_OK) {
        s_odr_hz = odr_hz;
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

/* FIFO off in the part: CTRL_REG6 back to ADD_INC only (FIFO_EN, WTM_EN and
 * P1_WTM clear), then bypass mode, which also empties the FIFO. */
static bm_err_t lis3dsh_fifo_off(void)
{
    bm_err_t err = BM_OK;
    if (s_fifo_hw) {
        err = write_reg(LIS3DSH_CTRL_REG6, lis3dsh_ctrl6(INT1_OFF));
        if (err == BM_OK) {
            err = write_reg(LIS3DSH_FIFO_CTRL, LIS3DSH_FIFO_BYPASS);
        }
        if (err == BM_OK) {
            s_fifo_hw = false;
        }
    }
    return err;
}

static bm_err_t lis3dsh_drdy(bm_acc_cb_t cb, void *ctx)
{
    s_int1 = INT1_OFF;
    s_rerun_due = false; /* INT1 ignored until data ready is set up */
    s_cb = cb;
    s_cb_ctx = ctx;
    bm_err_t err = lis3dsh_fifo_off();
    if (err == BM_OK) {
        /* DR_EN, IEA (active high), INT1_EN: data ready on INT1 (PE0). */
        err = write_reg(LIS3DSH_CTRL_REG3, lis3dsh_ctrl3(INT1_DRDY));
    }
    if (err == BM_OK) {
        s_int1 = INT1_DRDY;
    }
    return err;
}

static bm_err_t lis3dsh_fifo(uint8_t watermark, bm_acc_fifo_cb_t cb, void *ctx)
{
    if ((watermark == 0U) || (watermark > BM_ACC_FIFO_WTM_MAX)) {
        return BM_ERR_BADARG;
    }
    s_int1 = INT1_OFF;
    s_rerun_due = false; /* INT1 ignored until the FIFO is set up */
    s_fifo_cb = cb;
    s_fifo_ctx = ctx;
    s_wtm = watermark;
    /* Data ready off first (DR_EN clear, IEA and INT1_EN kept), so INT1 has
     * no source while the FIFO is set up. */
    bm_err_t err = write_reg(LIS3DSH_CTRL_REG3, lis3dsh_ctrl3(INT1_FIFO));
    if (err == BM_OK) {
        /* Bypass empties the FIFO, so the first watermark counts only
         * samples taken in stream mode (check against the datasheet). */
        s_fifo_hw = true;
        err = write_reg(LIS3DSH_FIFO_CTRL, LIS3DSH_FIFO_BYPASS);
    }
    if (err == BM_OK) {
        err = write_reg(LIS3DSH_CTRL_REG6, lis3dsh_ctrl6(INT1_FIFO));
    }
    if (err == BM_OK) {
        /* Stream mode: when full, the oldest sample is overwritten and
         * FIFO_SRC OVRN_FIFO is set. WTMP = watermark. */
        err = write_reg(LIS3DSH_FIFO_CTRL, (uint8_t)(LIS3DSH_FIFO_STREAM | watermark));
    }
    if (err == BM_OK) {
        s_int1 = INT1_FIFO;
    }
    return err;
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
        /* IEA, INT2_EN, INT1_EN, and DR_EN in data-ready mode: 0x58 or 0xD8. */
        s_wake_on = true;
        err = write_reg(LIS3DSH_CTRL_REG3, lis3dsh_ctrl3(s_int1));
    }
    return err;
}

static const acc_ops_t s_lis3dsh = {lis3dsh_init, lis3dsh_read, lis3dsh_drdy, lis3dsh_wake, lis3dsh_fifo, "LIS3DSH"};

/* ---- LIS302DL ---- */

static bm_err_t lis302dl_init(uint16_t odr_hz, uint8_t range_g)
{
    /* The part offers 100 Hz (DR = 0) and 400 Hz (DR = 1, CTRL_REG1 0xC7;
     * LIS302DL datasheet CTRL_REG1). 400 Hz is not offered here: the part
     * has no FIFO, so it would mean 400 data-ready interrupts a second, and
     * BM-ACC-07 asks for 400 Hz only together with the FIFO. */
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
    const bm_err_t err = write_reg(LIS302DL_CTRL_REG3, 0x04U); /* I1CFG = 100: data ready on INT1 */
    if (err == BM_OK) {
        s_int1 = INT1_DRDY;
    }
    return err;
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
        err = write_reg(LIS302DL_CTRL_REG3,
                        (uint8_t)(0x08U | ((s_int1 == INT1_DRDY) ? 0x04U : 0U))); /* FF_WU_1 on INT2 */
    }
    return err;
}

static bm_err_t lis302dl_fifo(uint8_t watermark, bm_acc_fifo_cb_t cb, void *ctx)
{
    (void)watermark;
    (void)cb;
    (void)ctx;
    return BM_ERR_UNSUPPORTED; /* no FIFO in the LIS302DL register map */
}

static const acc_ops_t s_lis302dl = {lis302dl_init, lis302dl_read, lis302dl_drdy,
                                     lis302dl_wake, lis302dl_fifo, "LIS302DL"};

const acc_ops_t *bm_acc_probe(uint8_t *raw_id)
{
    uint8_t id = 0U;
    s_type = BM_ACC_NONE;
    /* A new backend starts with no INT1 source and no motion wake. */
    s_int1 = INT1_OFF;
    s_rerun_due = false;
    s_wake_on = false;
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

static void drdy_deliver(void)
{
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

static void fifo_deliver(void)
{
    const uint8_t n = s_burst_n;
    for (uint32_t i = 0U; i < n; i++) {
        lis3dsh_convert(&s_burst_rx[1U + (6U * i)], s_fifo_mg[i]);
    }
    s_stats.samples += n;
    s_stats.fifo_bursts++;
    if (s_burst_ovrn != 0U) {
        s_stats.fifo_overruns++;
    }
    const bm_acc_fifo_cb_t cb = s_fifo_cb;
    if (cb != NULL) {
        cb((const int16_t(*)[3])s_fifo_mg, n, s_burst_ovrn, s_fifo_ctx);
    }
}

/* A burst finished: deliver it. Returns true when the FIFO path should run
 * another drain step (FIFO_SRC may still show WTM). */
static bool burst_complete(bm_err_t st)
{
    if (st != BM_OK) {
        s_stats.bus_errors++;
        return false;
    }
    if (s_burst_mode != s_int1) {
        return false; /* the INT1 mode changed while the burst ran: dropped */
    }
    if (s_burst_mode == INT1_FIFO) {
        fifo_deliver();
        if (s_drain_left > 0U) {
            s_drain_left--;
            return true;
        }
        return false;
    }
    drdy_deliver();
    return false;
}

/* DMA completion: the next drain step runs from a fresh INT1 interrupt that
 * the board pends, not from here, so nothing nests (MISRA C:2012 17.2). */
static void burst_done(bm_err_t st, void *ctx)
{
    (void)ctx;
    if (burst_complete(st) && (s_bus->rerun != NULL)) {
        uint8_t src = 0U;
        if ((read_regs(LIS3DSH_FIFO_SRC, &src, 1U) == BM_OK) && ((src & LIS3DSH_FIFO_SRC_WTM) != 0U)) {
            s_rerun_due = true; /* still at the watermark: one more step */
            s_bus->rerun();
        }
    }
}

/* Start a burst. With a synchronous bus it completes here, and the return
 * value says whether the FIFO drain wants another step; with DMA it returns
 * false and burst_done() takes over. */
static bool start_burst(size_t len)
{
    if (s_bus->xfer_async != NULL) {
        if (s_bus->xfer_async(s_burst_tx, s_burst_rx, len, burst_done, NULL) != BM_OK) {
            s_stats.bus_errors++;
        }
        return false;
    }
    return burst_complete(s_bus->xfer(s_burst_tx, s_burst_rx, len));
}

/* FIFO watermark (BM-ACC-07): FIFO_SRC first, for the fill level (FSS) and
 * OVRN, then one burst of FSS x 6 bytes from OUT_X_L, so the whole fill level
 * is read, not one watermark's worth. With FIFO_EN and ADD_INC the address
 * wraps from OUT_Z_H (0x2D) back to OUT_X_L and each wrap pops the next
 * sample, so one burst reads consecutive samples (LIS3DSH datasheet FIFO
 * description; check against the datasheet). After the burst FIFO_SRC is read
 * again and, while WTM is still set, the next burst follows (at most
 * FIFO_DRAIN_MAX per edge). INT1 is a level (P1_WTM) on an edge-triggered
 * line: if an edge was ever missed (a Stop, EXTI 0 lent to the CAN wake, a
 * late interrupt) and the FIFO were drained only one watermark at a time,
 * INT1 would never fall, no new edge would come, and sampling would stop for
 * good. Draining below the watermark lets INT1 fall so the next edge comes. */
static void fifo_burst(bool first)
{
    bool again = true;
    bool count_skip = first;
    while (again) {
        uint8_t src = 0U;
        if (read_regs(LIS3DSH_FIFO_SRC, &src, 1U) != BM_OK) {
            return; /* counted as a bus error; the stall check retries */
        }
        if ((src & LIS3DSH_FIFO_SRC_WTM) == 0U) {
            if (count_skip) {
                s_stats.fifo_skipped++; /* not a watermark: nothing to drain */
            }
            return;
        }
        uint8_t n = (uint8_t)(src & LIS3DSH_FIFO_SRC_FSS);
        if (n < s_wtm) {
            n = s_wtm; /* WTM set means at least a watermark is waiting */
        }
        if (n > BM_ACC_FIFO_WTM_MAX) {
            n = BM_ACC_FIFO_WTM_MAX;
        }
        const size_t len = 1U + (6U * (size_t)n);
        (void)memset(s_burst_tx, 0, len);
        s_burst_tx[0] = (uint8_t)(BM_ACC_READ | LIS3DSH_OUT_X_L);
        s_burst_mode = INT1_FIFO;
        s_burst_n = n;
        s_burst_ovrn = ((src & LIS3DSH_FIFO_SRC_OVRN) != 0U) ? 1U : 0U;
        again = start_burst(len); /* synchronous bus: drain on in this loop */
        count_skip = false;
    }
}

static void fifo_on_int1(void)
{
    if (s_rerun_due) {
        s_rerun_due = false; /* a drain step pended by burst_done() */
        fifo_burst(false);
    } else {
        s_drain_left = FIFO_DRAIN_MAX;
        fifo_burst(true);
    }
}

static void drdy_on_int1(void)
{
    (void)memset(s_burst_tx, 0, DRDY_BURST_LEN);
    s_burst_tx[0] = (s_type == BM_ACC_LIS3DSH) ? (uint8_t)(BM_ACC_READ | LIS3DSH_OUT_X_L)
                                               : (uint8_t)(BM_ACC_READ | BM_ACC_LIS302DL_MULTI | 0x28U);
    s_burst_mode = INT1_DRDY;
    (void)start_burst(DRDY_BURST_LEN); /* data ready: one burst, never chained */
}

void bm_acc_on_drdy(void)
{
    if ((s_bus == NULL) || (s_type == BM_ACC_NONE) || (s_type == BM_ACC_UNKNOWN)) {
        return;
    }
    const uint8_t mode = s_int1;
    if (mode == INT1_FIFO) {
        fifo_on_int1();
    } else if (mode == INT1_DRDY) {
        drdy_on_int1();
    } else {
        /* no INT1 source enabled */
    }
}

void bm_acc_poll(uint32_t now_ms)
{
    static uint32_t last_count;
    const uint8_t mode = s_int1;
    if (mode == INT1_OFF) {
        return;
    }
    if (s_stats.samples != last_count) {
        last_count = s_stats.samples;
        s_last_sample_ms = now_ms;
        return;
    }
    uint32_t limit = 50U;
    if (mode == INT1_FIFO) {
        limit += ((uint32_t)s_wtm * 1000U) / s_odr_hz; /* one watermark period */
    }
    if ((now_ms - s_last_sample_ms) >= limit) {
        /* An INT1 edge was missed on the edge-triggered line: data ready stays
         * high until the outputs are read (section 6.12), the watermark until
         * the FIFO level drops below it. Running the INT1 path once clears it
         * so the next edge can come. */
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
