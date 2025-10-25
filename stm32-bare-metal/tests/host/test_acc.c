/* SPDX-License-Identifier: Apache-2.0 */
/* UT-ACC-01, UT-ACC-02: accelerometer backend selection from WHO_AM_I
 * through a fake bus that replays a register file, and the integer
 * milli-g conversions. UT-ACC-03 to UT-ACC-07: 400 Hz and the FIFO
 * watermark mode (BM-ACC-07) through the same fake, which also models the
 * LIS3DSH FIFO read (a burst from OUT_X_L wraps at OUT_Z_H and pops a
 * sample) and an asynchronous SPI DMA burst completed by the test. */
#include <string.h>

#include "unity.h"

#include "bm_acc.h"

static uint8_t s_regs[128];
static bool s_lis302dl;
static uint32_t s_xfers;
static bm_err_t s_xfer_ret;

/* Register writes in order: (register, value). */
static uint8_t s_wlog[32][2];
static uint32_t s_wn;

/* The fake LIS3DSH FIFO, raw counts, oldest at s_fifo_head. */
static int16_t s_fifo[64][3];
static uint32_t s_fifo_head;
static uint32_t s_fifo_n;

static bool s_fifo_ovrn; /* OVRN_FIFO: reported once by the next FIFO_SRC read */

/* FIFO_SRC as the part reports it: WTM when the level is at or above the
 * watermark (FIFO_CTRL WTMP), OVRN_FIFO, EMPTY, FSS = unread samples. */
static uint8_t fake_fifo_src(void)
{
    const uint32_t wtm = s_regs[0x2E] & 0x1FU;
    const uint32_t fss = (s_fifo_n > 31U) ? 31U : s_fifo_n;
    uint8_t v = (uint8_t)fss;
    if ((wtm != 0U) && (s_fifo_n >= wtm)) {
        v |= 0x80U;
    }
    if (s_fifo_ovrn) {
        v |= 0x40U;
        s_fifo_ovrn = false;
    }
    if (s_fifo_n == 0U) {
        v |= 0x20U;
    }
    return v;
}

static bool fake_fifo_on(void)
{
    return !s_lis302dl && ((s_regs[0x25] & 0x40U) != 0U) && ((s_regs[0x2E] & 0xE0U) != 0U);
}

static void fifo_push(int16_t x, int16_t y, int16_t z)
{
    TEST_ASSERT_TRUE(s_fifo_n < 64U);
    const uint32_t i = (s_fifo_head + s_fifo_n) % 64U;
    s_fifo[i][0] = x;
    s_fifo[i][1] = y;
    s_fifo[i][2] = z;
    s_fifo_n++;
}

/* SPI framing as the parts define it: address byte (bit 7 read; on the
 * LIS302DL bit 6 enables auto-increment), then data. */
static bm_err_t fake_xfer(const uint8_t *tx, uint8_t *rx, size_t len)
{
    s_xfers++;
    if (s_xfer_ret != BM_OK) {
        return s_xfer_ret;
    }
    const bool read = (tx[0] & 0x80U) != 0U;
    const bool inc = s_lis302dl ? ((tx[0] & 0x40U) != 0U) : true;
    uint8_t reg = (uint8_t)(tx[0] & (s_lis302dl ? 0x3FU : 0x7FU));
    rx[0] = 0U;
    for (size_t i = 1; i < len; i++) {
        const bool fifo_out = read && fake_fifo_on() && (reg >= 0x28U) && (reg <= 0x2DU);
        if (fifo_out) {
            const int16_t v = (s_fifo_n > 0U) ? s_fifo[s_fifo_head % 64U][(reg - 0x28U) / 2U] : 0;
            rx[i] = (((reg - 0x28U) % 2U) == 0U) ? (uint8_t)((uint16_t)v & 0xFFU) : (uint8_t)((uint16_t)v >> 8);
        } else if (read && (reg == 0x2FU) && fake_fifo_on()) {
            rx[i] = fake_fifo_src();
        } else if (read) {
            rx[i] = s_regs[reg];
        } else {
            s_regs[reg] = tx[i];
            if ((i == 1U) && (s_wn < 32U)) {
                s_wlog[s_wn][0] = reg;
                s_wlog[s_wn][1] = tx[i];
                s_wn++;
            }
            rx[i] = 0U;
        }
        if (fifo_out && (reg == 0x2DU)) {
            reg = 0x28U; /* FIFO read: wrap to OUT_X_L and pop the sample */
            if (s_fifo_n > 0U) {
                s_fifo_head = (s_fifo_head + 1U) % 64U;
                s_fifo_n--;
            }
        } else if (inc) {
            reg = (uint8_t)((reg + 1U) & 0x7FU);
        }
    }
    return BM_OK;
}

/* Asynchronous burst: started by the driver, completed by the test as the
 * DMA interrupt would. */
static struct {
    const uint8_t *tx;
    uint8_t *rx;
    size_t len;
    void (*done)(bm_err_t, void *);
    void *ctx;
    bool pending;
} s_async;
static bm_err_t s_async_ret;

static bm_err_t fake_xfer_async(const uint8_t *tx, uint8_t *rx, size_t len, void (*done)(bm_err_t, void *), void *ctx)
{
    if (s_async_ret != BM_OK) {
        return s_async_ret;
    }
    s_async.tx = tx;
    s_async.rx = rx;
    s_async.len = len;
    s_async.done = done;
    s_async.ctx = ctx;
    s_async.pending = true;
    return BM_OK;
}

static void complete_async(bm_err_t st)
{
    TEST_ASSERT_TRUE(s_async.pending);
    s_async.pending = false;
    if (st == BM_OK) {
        (void)fake_xfer(s_async.tx, s_async.rx, s_async.len);
    }
    s_async.done(st, s_async.ctx);
}

static uint32_t s_reruns; /* EXTI 0 pended again by the driver */
static void fake_rerun(void)
{
    s_reruns++;
}

static const bm_acc_bus_t s_bus = {fake_xfer, NULL, NULL};
static const bm_acc_bus_t s_bus_dma = {fake_xfer, fake_xfer_async, fake_rerun};

static int16_t s_cb_mg[3];
static uint32_t s_cb_n;
static void cb(const int16_t mg[3], void *ctx)
{
    (void)ctx;
    memcpy(s_cb_mg, mg, sizeof s_cb_mg);
    s_cb_n++;
}

static uint32_t s_fcb_calls;
static uint8_t s_fcb_n;
static uint8_t s_fcb_ovrn;
static void *s_fcb_ctx;
static int16_t s_fcb_mg[BM_ACC_FIFO_WTM_MAX][3];
static void fifo_cb(const int16_t (*mg)[3], uint8_t n, uint8_t overrun, void *ctx)
{
    TEST_ASSERT_TRUE(n <= BM_ACC_FIFO_WTM_MAX);
    memcpy(s_fcb_mg, mg, (size_t)n * sizeof mg[0]);
    s_fcb_n = n;
    s_fcb_ovrn = overrun;
    s_fcb_ctx = ctx;
    s_fcb_calls++;
}

void setUp(void)
{
    s_reruns = 0U;
    s_fifo_ovrn = false;
    memset(s_regs, 0, sizeof s_regs);
    s_lis302dl = false;
    s_xfers = 0U;
    s_xfer_ret = BM_OK;
    s_wn = 0U;
    s_fifo_head = 0U;
    s_fifo_n = 0U;
    memset(&s_async, 0, sizeof s_async);
    s_async_ret = BM_OK;
    s_cb_n = 0U;
    s_fcb_calls = 0U;
    s_fcb_n = 0U;
    s_fcb_ovrn = 0U;
    s_fcb_ctx = NULL;
    bm_acc_set_bus(&s_bus);
}

void tearDown(void)
{
}

static const acc_ops_t *probe_lis3dsh(const bm_acc_bus_t *bus)
{
    bm_acc_set_bus(bus);
    s_regs[0x0F] = 0x3FU;
    const acc_ops_t *ops = bm_acc_probe(NULL);
    TEST_ASSERT_NOT_NULL(ops);
    return ops;
}

static void wlog_is(const uint8_t (*want)[2], uint32_t n)
{
    TEST_ASSERT_EQUAL_UINT32(n, s_wn);
    for (uint32_t i = 0U; i < n; i++) {
        TEST_ASSERT_EQUAL_HEX8(want[i][0], s_wlog[i][0]);
        TEST_ASSERT_EQUAL_HEX8(want[i][1], s_wlog[i][1]);
    }
}

/* UT-ACC-01: LIS3DSH (0x3F), LIS302DL (0x3B) and an unknown ID. */
static void test_UT_ACC_01_backend_selection(void)
{
    uint8_t id = 0U;
    s_regs[0x0F] = 0x3FU;
    const acc_ops_t *ops = bm_acc_probe(&id);
    TEST_ASSERT_NOT_NULL(ops);
    TEST_ASSERT_EQUAL_STRING("LIS3DSH", ops->name);
    TEST_ASSERT_EQUAL(BM_ACC_LIS3DSH, bm_acc_type());
    TEST_ASSERT_EQUAL(BM_OK, ops->init(100U, 2U));
    TEST_ASSERT_EQUAL_HEX8(0x6FU, s_regs[LIS3DSH_CTRL_REG4]); /* 100 Hz, BDU, XYZ */
    TEST_ASSERT_EQUAL_HEX8(0x00U, s_regs[LIS3DSH_CTRL_REG5]); /* +/-2 g */
    TEST_ASSERT_EQUAL_HEX8(0x10U, s_regs[LIS3DSH_CTRL_REG6]); /* ADD_INC */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, ops->init(50U, 2U));
    /* register dump replay: X = +1 g, Y = -0.5 g, Z = 0 */
    const int16_t raw[3] = {16667, -8333, 0};
    memcpy(&s_regs[LIS3DSH_OUT_X_L], raw, sizeof raw);
    int16_t mg[3];
    TEST_ASSERT_EQUAL(BM_OK, ops->read_xyz_mg(mg));
    TEST_ASSERT_EQUAL_INT16(1000, mg[0]);
    TEST_ASSERT_EQUAL_INT16(-499, mg[1]);
    TEST_ASSERT_EQUAL_INT16(0, mg[2]);
    /* data ready: DR_EN, IEA, INT1_EN; the burst path converts the same */
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_drdy_irq(cb, NULL));
    TEST_ASSERT_EQUAL_HEX8(0xC8U, s_regs[LIS3DSH_CTRL_REG3]);
    bm_acc_on_drdy();
    TEST_ASSERT_EQUAL_UINT32(1U, s_cb_n);
    TEST_ASSERT_EQUAL_INT16(1000, s_cb_mg[0]);

    setUp();
    s_lis302dl = true;
    s_regs[0x0F] = 0x3BU;
    ops = bm_acc_probe(&id);
    TEST_ASSERT_NOT_NULL(ops);
    TEST_ASSERT_EQUAL_STRING("LIS302DL", ops->name);
    TEST_ASSERT_EQUAL(BM_OK, ops->init(100U, 2U));
    TEST_ASSERT_EQUAL_HEX8(0x47U, s_regs[LIS302DL_CTRL_REG1]);
    s_regs[0x29] = 56U;                 /* X: 56 x 18 = 1008 mg */
    s_regs[0x2B] = (uint8_t)(int8_t)-3; /* Y: -54 mg */
    s_regs[0x2D] = 0U;
    TEST_ASSERT_EQUAL(BM_OK, ops->read_xyz_mg(mg));
    TEST_ASSERT_EQUAL_INT16(1008, mg[0]);
    TEST_ASSERT_EQUAL_INT16(-54, mg[1]);
    TEST_ASSERT_EQUAL_INT16(0, mg[2]);

    setUp();
    s_regs[0x0F] = 0x44U; /* IIS2DLPC on MB997G: not supported */
    TEST_ASSERT_NULL(bm_acc_probe(&id));
    TEST_ASSERT_EQUAL_HEX8(0x44U, id);
    TEST_ASSERT_EQUAL(BM_ACC_UNKNOWN, bm_acc_type());
    bm_acc_on_drdy(); /* no backend: nothing happens */
    TEST_ASSERT_EQUAL_UINT32(0U, s_cb_n);
}

/* UT-ACC-02: conversions match the datasheet sensitivities. */
static void test_UT_ACC_02_conversion(void)
{
    TEST_ASSERT_EQUAL_INT16(0, bm_acc_lis3dsh_mg(0));
    TEST_ASSERT_EQUAL_INT16(1000, bm_acc_lis3dsh_mg(16667));
    TEST_ASSERT_EQUAL_INT16(-1000, bm_acc_lis3dsh_mg(-16667));
    TEST_ASSERT_EQUAL_INT16(1966, bm_acc_lis3dsh_mg(32767)); /* full scale near 2 g */
    TEST_ASSERT_EQUAL_INT16(-1966, bm_acc_lis3dsh_mg(-32768));
    TEST_ASSERT_EQUAL_INT16(18, bm_acc_lis302dl_mg(1));
    TEST_ASSERT_EQUAL_INT16(2286, bm_acc_lis302dl_mg(127)); /* +2.3 g */
    TEST_ASSERT_EQUAL_INT16(-2304, bm_acc_lis302dl_mg(-128));
}

/* Stall check: no sample for 50 ms re-reads the outputs and counts it. */
static void test_UT_ACC_01_drdy_stall(void)
{
    s_regs[0x0F] = 0x3FU;
    const acc_ops_t *ops = bm_acc_probe(NULL);
    TEST_ASSERT_NOT_NULL(ops);
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_drdy_irq(cb, NULL));
    bm_acc_stats_t st0;
    bm_acc_get_stats(&st0);
    bm_acc_poll(1000U);
    bm_acc_poll(1049U);
    bm_acc_stats_t st1;
    bm_acc_get_stats(&st1);
    TEST_ASSERT_EQUAL_UINT32(st0.drdy_stalls, st1.drdy_stalls);
    bm_acc_poll(1100U);
    bm_acc_get_stats(&st1);
    TEST_ASSERT_EQUAL_UINT32(st0.drdy_stalls + 1U, st1.drdy_stalls);
}

/* UT-ACC-03: init(400, 2) programs CTRL_REG4 0x7F (ODR 0111, BDU, XYZ);
 * init(100, 2) writes exactly what it always wrote; any other combination
 * is BM_ERR_BADARG with no bus traffic, on both backends. */
static void test_UT_ACC_03_init_400hz(void)
{
    const acc_ops_t *ops = probe_lis3dsh(&s_bus);
    s_wn = 0U;
    TEST_ASSERT_EQUAL(BM_OK, ops->init(400U, 2U));
    static const uint8_t w400[][2] = {{0x20U, 0x7FU}, {0x24U, 0x00U}, {0x25U, 0x10U}};
    wlog_is(w400, 3U);

    s_wn = 0U;
    TEST_ASSERT_EQUAL(BM_OK, ops->init(100U, 2U));
    static const uint8_t w100[][2] = {{0x20U, 0x6FU}, {0x24U, 0x00U}, {0x25U, 0x10U}};
    wlog_is(w100, 3U);

    static const uint16_t bad[][2] = {{400U, 4U}, {400U, 0U},  {100U, 4U}, {200U, 2U},
                                      {800U, 2U}, {1600U, 2U}, {0U, 2U},   {50U, 2U}};
    s_wn = 0U;
    const uint32_t x0 = s_xfers;
    for (size_t i = 0U; i < (sizeof bad / sizeof bad[0]); i++) {
        TEST_ASSERT_EQUAL(BM_ERR_BADARG, ops->init(bad[i][0], (uint8_t)bad[i][1]));
    }
    TEST_ASSERT_EQUAL_UINT32(x0, s_xfers);
    TEST_ASSERT_EQUAL_HEX8(0x6FU, s_regs[LIS3DSH_CTRL_REG4]);

    /* A bus error stops the sequence and is returned. */
    s_xfer_ret = BM_ERR_TIMEOUT;
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, ops->init(400U, 2U));
    s_xfer_ret = BM_OK;

    /* LIS302DL: 100 Hz only (DR = 1 would be 400 Hz; not offered). */
    setUp();
    s_lis302dl = true;
    s_regs[0x0F] = 0x3BU;
    ops = bm_acc_probe(NULL);
    TEST_ASSERT_NOT_NULL(ops);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, ops->init(400U, 2U));
    TEST_ASSERT_EQUAL_UINT32(0U, s_wn);
    TEST_ASSERT_EQUAL(BM_OK, ops->init(100U, 2U));
    TEST_ASSERT_EQUAL_HEX8(0x47U, s_regs[LIS302DL_CTRL_REG1]);
}

/* UT-ACC-04: enable_fifo writes CTRL_REG3 0x48 (DR_EN off, IEA, INT1_EN),
 * FIFO_CTRL bypass, CTRL_REG6 0x74 (FIFO_EN, WTM_EN, ADD_INC, P1_WTM), then
 * FIFO_CTRL stream mode with the watermark; watermark 0 and above 31 are
 * BM_ERR_BADARG with no bus traffic. */
static void test_UT_ACC_04_enable_fifo_sequence(void)
{
    const acc_ops_t *ops = probe_lis3dsh(&s_bus);
    TEST_ASSERT_EQUAL(BM_OK, ops->init(400U, 2U));
    s_wn = 0U;
    int ctx = 7;
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(25U, fifo_cb, &ctx));
    static const uint8_t w25[][2] = {{0x23U, 0x48U}, {0x2EU, 0x00U}, {0x25U, 0x74U}, {0x2EU, 0x59U}};
    wlog_is(w25, 4U);

    const uint32_t x0 = s_xfers;
    s_wn = 0U;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, ops->enable_fifo(0U, fifo_cb, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, ops->enable_fifo(32U, fifo_cb, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, ops->enable_fifo(255U, fifo_cb, NULL));
    TEST_ASSERT_EQUAL_UINT32(x0, s_xfers);
    TEST_ASSERT_EQUAL_HEX8(0x59U, s_regs[LIS3DSH_FIFO_CTRL]); /* the 25 still stands */

    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(1U, fifo_cb, NULL));
    TEST_ASSERT_EQUAL_HEX8(0x41U, s_regs[LIS3DSH_FIFO_CTRL]);
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(31U, fifo_cb, NULL));
    TEST_ASSERT_EQUAL_HEX8(0x5FU, s_regs[LIS3DSH_FIFO_CTRL]);

    /* init() in FIFO mode keeps the FIFO bits in CTRL_REG6. */
    TEST_ASSERT_EQUAL(BM_OK, ops->init(400U, 2U));
    TEST_ASSERT_EQUAL_HEX8(0x74U, s_regs[LIS3DSH_CTRL_REG6]);

    /* Motion wake in FIFO mode: INT2_EN added, DR_EN stays off. */
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_motion_wake(250U));
    TEST_ASSERT_EQUAL_HEX8(0x58U, s_regs[LIS3DSH_CTRL_REG3]);

    /* A bus error during the enable leaves INT1 ignored; a retry works. */
    s_xfer_ret = BM_ERR_BUSY;
    TEST_ASSERT_EQUAL(BM_ERR_BUSY, ops->enable_fifo(8U, fifo_cb, NULL));
    s_xfer_ret = BM_OK;
    const uint32_t x1 = s_xfers;
    bm_acc_on_drdy();
    TEST_ASSERT_EQUAL_UINT32(x1, s_xfers); /* no FIFO_SRC read: mode off */
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(8U, fifo_cb, NULL));
    TEST_ASSERT_EQUAL_HEX8(0x48U, s_regs[LIS3DSH_FIFO_CTRL]);
}

/* UT-ACC-05: the watermark interrupt reads FIFO_SRC, starts one burst of
 * watermark x 6 bytes from OUT_X_L and, on the DMA completion, calls the
 * callback once with n = watermark converted samples and the OVRN flag. */
static void test_UT_ACC_05_watermark_isr(void)
{
    const acc_ops_t *ops = probe_lis3dsh(&s_bus_dma);
    TEST_ASSERT_EQUAL(BM_OK, ops->init(400U, 2U));
    int ctx = 3;
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(4U, fifo_cb, &ctx));
    bm_acc_stats_t st0;
    bm_acc_get_stats(&st0);

    fifo_push(16667, -8333, 0);
    fifo_push(1000, 2000, 3000);
    fifo_push(-16667, 32767, -32768);
    fifo_push(1, -1, 100);
    bm_acc_on_drdy(); /* FIFO_SRC: WTM, FSS = 4 */
    TEST_ASSERT_TRUE(s_async.pending);
    TEST_ASSERT_EQUAL_UINT32(1U + (4U * 6U), s_async.len);
    TEST_ASSERT_EQUAL_HEX8(0xA8U, s_async.tx[0]); /* read OUT_X_L */
    TEST_ASSERT_EQUAL_UINT32(0U, s_fcb_calls);    /* not before the DMA completes */
    fifo_push(500, 500, 500);                     /* arrives during the burst: stays in the FIFO */
    complete_async(BM_OK);
    TEST_ASSERT_EQUAL_UINT32(1U, s_fcb_calls);
    TEST_ASSERT_EQUAL_UINT8(4U, s_fcb_n);
    TEST_ASSERT_EQUAL_UINT8(0U, s_fcb_ovrn);
    TEST_ASSERT_EQUAL_PTR(&ctx, s_fcb_ctx);
    TEST_ASSERT_EQUAL_UINT32(1U, s_fifo_n); /* the four FSS counted, no more */
    TEST_ASSERT_FALSE(s_async.pending);     /* level 1, below the watermark: done */
    static const int16_t want[4][3] = {{1000, -499, 0}, {60, 120, 180}, {-1000, 1966, -1966}, {0, 0, 6}};
    TEST_ASSERT_EQUAL_INT16_ARRAY(&want[0][0], &s_fcb_mg[0][0], 12U);
    bm_acc_stats_t st1;
    bm_acc_get_stats(&st1);
    TEST_ASSERT_EQUAL_UINT32(st0.samples + 4U, st1.samples);
    TEST_ASSERT_EQUAL_UINT32(st0.fifo_bursts + 1U, st1.fifo_bursts);
    TEST_ASSERT_EQUAL_UINT32(st0.fifo_overruns, st1.fifo_overruns);

    /* OVRN at the watermark is passed on and counted. */
    for (int k = 0; k < 3; k++) {
        fifo_push(0, 0, 16667);
    }
    s_fifo_ovrn = true;
    bm_acc_on_drdy();
    complete_async(BM_OK);
    TEST_ASSERT_EQUAL_UINT32(2U, s_fcb_calls);
    TEST_ASSERT_EQUAL_UINT8(4U, s_fcb_n);
    TEST_ASSERT_EQUAL_UINT8(1U, s_fcb_ovrn);
    TEST_ASSERT_EQUAL_INT16(30, s_fcb_mg[0][0]); /* the 500 left from the first burst */
    TEST_ASSERT_EQUAL_INT16(1000, s_fcb_mg[3][2]);
    bm_acc_get_stats(&st1);
    TEST_ASSERT_EQUAL_UINT32(st0.fifo_overruns + 1U, st1.fifo_overruns);

    /* INT1 with WTM clear: no burst, counted as skipped. */
    fifo_push(0, 0, 0);
    fifo_push(0, 0, 0);
    fifo_push(0, 0, 0);
    bm_acc_on_drdy();
    TEST_ASSERT_FALSE(s_async.pending);
    bm_acc_get_stats(&st1);
    TEST_ASSERT_EQUAL_UINT32(st0.fifo_skipped + 1U, st1.fifo_skipped);

    /* FIFO_SRC read fails: no burst, a bus error. */
    fifo_push(0, 0, 0);
    s_xfer_ret = BM_ERR_BUSY;
    bm_acc_on_drdy();
    s_xfer_ret = BM_OK;
    TEST_ASSERT_FALSE(s_async.pending);
    bm_acc_get_stats(&st1);
    TEST_ASSERT_EQUAL_UINT32(st0.bus_errors + 1U, st1.bus_errors);

    /* The burst cannot start, or completes with an error: no callback. */
    s_async_ret = BM_ERR_BUSY;
    bm_acc_on_drdy();
    s_async_ret = BM_OK;
    bm_acc_on_drdy();
    complete_async(BM_ERR_HW);
    TEST_ASSERT_EQUAL_UINT32(2U, s_fcb_calls);
    bm_acc_get_stats(&st1);
    TEST_ASSERT_EQUAL_UINT32(st0.bus_errors + 3U, st1.bus_errors);

    /* Watermark 31: one 187-byte burst, 31 samples. */
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(31U, fifo_cb, NULL));
    s_fifo_head = 0U;
    s_fifo_n = 0U;
    for (int16_t k = 0; k < 31; k++) {
        fifo_push((int16_t)(k * 100), (int16_t)-k, 0);
    }
    bm_acc_on_drdy();
    TEST_ASSERT_EQUAL_UINT32(BM_ACC_FIFO_BURST_MAX, s_async.len);
    complete_async(BM_OK);
    TEST_ASSERT_EQUAL_UINT8(31U, s_fcb_n);
    TEST_ASSERT_EQUAL_UINT32(0U, s_fifo_n);
    TEST_ASSERT_EQUAL_INT16(0, s_fcb_mg[0][0]);
    TEST_ASSERT_EQUAL_INT16(180, s_fcb_mg[30][0]); /* 3000 counts */
    TEST_ASSERT_NULL(s_fcb_ctx);
}

/* UT-ACC-08 (BM-ACC-07): the watermark handler drains the whole fill level,
 * burst after burst while FIFO_SRC still shows WTM, so a missed INT1 edge
 * (INT1 stays high while the level is at or above the watermark, and an
 * edge-triggered line sees no new edge) does not stall sampling for good. */
static void test_UT_ACC_08_missed_edge_drains_below_watermark(void)
{
    const acc_ops_t *ops = probe_lis3dsh(&s_bus_dma);
    TEST_ASSERT_EQUAL(BM_OK, ops->init(400U, 2U));
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(25U, fifo_cb, NULL));
    bm_acc_stats_t st0;
    bm_acc_get_stats(&st0);
    /* The edge at 25 was missed: 31 samples waiting, INT1 high. */
    for (int16_t k = 0; k < 31; k++) {
        fifo_push(k, 0, 0);
    }
    s_fifo_ovrn = true;
    bm_acc_poll(1000U);
    bm_acc_poll(1000U + 50U + 62U); /* the stall check: 50 ms + one watermark period */
    TEST_ASSERT_TRUE(s_async.pending);
    TEST_ASSERT_EQUAL_UINT32(1U + (31U * 6U), s_async.len); /* the whole fill level */
    for (int16_t k = 0; k < 26; k++) {
        fifo_push(100, 0, 0); /* more arrive while the burst runs */
    }
    complete_async(BM_OK);
    TEST_ASSERT_EQUAL_UINT8(31U, s_fcb_n);
    TEST_ASSERT_EQUAL_UINT8(1U, s_fcb_ovrn);
    TEST_ASSERT_FALSE(s_async.pending);     /* not chained inside the DMA completion */
    TEST_ASSERT_EQUAL_UINT32(1U, s_reruns); /* EXTI 0 pended for the next step */
    bm_acc_on_drdy();                       /* that interrupt: still at the watermark */
    TEST_ASSERT_TRUE(s_async.pending);
    TEST_ASSERT_EQUAL_UINT32(1U + (26U * 6U), s_async.len);
    complete_async(BM_OK);
    TEST_ASSERT_EQUAL_UINT8(26U, s_fcb_n);
    TEST_ASSERT_EQUAL_UINT8(0U, s_fcb_ovrn);
    bm_acc_on_drdy();                   /* the pended step finds the level below the watermark */
    TEST_ASSERT_FALSE(s_async.pending); /* INT1 falls */
    TEST_ASSERT_EQUAL_UINT32(0U, s_fifo_n);
    bm_acc_stats_t st1;
    bm_acc_get_stats(&st1);
    TEST_ASSERT_EQUAL_UINT32(st0.samples + 57U, st1.samples);
    TEST_ASSERT_EQUAL_UINT32(st0.drdy_stalls + 1U, st1.drdy_stalls);
    /* The next edge is an ordinary watermark again. */
    for (int16_t k = 0; k < 25; k++) {
        fifo_push(0, 0, 0);
    }
    bm_acc_on_drdy();
    complete_async(BM_OK);
    TEST_ASSERT_EQUAL_UINT8(25U, s_fcb_n);
    TEST_ASSERT_FALSE(s_async.pending);

    /* The drain is bounded: a FIFO that refills faster than it is read does
     * not keep the interrupt busy for ever. */
    uint32_t bursts = 0U;
    for (int16_t k = 0; k < 31; k++) {
        fifo_push(0, 0, 0);
    }
    const uint32_t reruns0 = s_reruns;
    bm_acc_on_drdy();
    while (s_async.pending && (bursts < 20U)) {
        for (int16_t k = 0; k < 31; k++) {
            fifo_push(0, 0, 0);
        }
        const uint32_t r0 = s_reruns;
        complete_async(BM_OK);
        bursts++;
        if (s_reruns != r0) {
            bm_acc_on_drdy(); /* the pended EXTI 0 interrupt */
        }
    }
    TEST_ASSERT_EQUAL_UINT32(5U, bursts); /* the first burst and FIFO_DRAIN_MAX more */
    TEST_ASSERT_EQUAL_UINT32(reruns0 + 4U, s_reruns);

    /* A synchronous bus drains in a loop, with the same bound. */
    const acc_ops_t *sync = probe_lis3dsh(&s_bus);
    TEST_ASSERT_EQUAL(BM_OK, sync->init(400U, 2U));
    TEST_ASSERT_EQUAL(BM_OK, sync->enable_fifo(10U, fifo_cb, NULL));
    s_fifo_head = 0U;
    s_fifo_n = 0U;
    for (int16_t k = 0; k < 31; k++) {
        fifo_push(0, 0, 0);
    }
    const uint32_t calls0 = s_fcb_calls;
    bm_acc_on_drdy();
    TEST_ASSERT_EQUAL_UINT32(calls0 + 1U, s_fcb_calls); /* 31 in one burst, then below 10 */
    TEST_ASSERT_EQUAL_UINT32(0U, s_fifo_n);
}

/* UT-ACC-05: a missed watermark edge is recovered by the stall check after
 * 50 ms plus one watermark period (4 samples at 400 Hz: 10 ms). */
static void test_UT_ACC_05_fifo_stall(void)
{
    const acc_ops_t *ops = probe_lis3dsh(&s_bus);
    TEST_ASSERT_EQUAL(BM_OK, ops->init(400U, 2U));
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(4U, fifo_cb, NULL));
    for (int k = 0; k < 4; k++) {
        fifo_push(0, 0, 16667);
    }
    bm_acc_on_drdy(); /* synchronous bus: delivered at once */
    TEST_ASSERT_EQUAL_UINT32(1U, s_fcb_calls);
    bm_acc_stats_t st0;
    bm_acc_get_stats(&st0);
    bm_acc_poll(5000U); /* sees the new samples */
    bm_acc_poll(5059U);
    bm_acc_stats_t st1;
    bm_acc_get_stats(&st1);
    TEST_ASSERT_EQUAL_UINT32(st0.drdy_stalls, st1.drdy_stalls);
    for (int k = 0; k < 4; k++) {
        fifo_push(0, 0, 16667);
    }
    bm_acc_poll(5060U);
    bm_acc_get_stats(&st1);
    TEST_ASSERT_EQUAL_UINT32(st0.drdy_stalls + 1U, st1.drdy_stalls);
    TEST_ASSERT_EQUAL_UINT32(2U, s_fcb_calls);
    TEST_ASSERT_EQUAL_INT16(1000, s_fcb_mg[3][2]);
}

/* UT-ACC-06: data ready and the FIFO watermark exclude each other on INT1.
 * Enabling data ready turns the FIFO off (CTRL_REG6 0x10, FIFO_CTRL bypass)
 * before DR_EN; enabling the FIFO clears DR_EN first. Only the enabled
 * mode's callback runs, and a burst in flight across a switch is dropped. */
static void test_UT_ACC_06_drdy_fifo_exclusive(void)
{
    const acc_ops_t *ops = probe_lis3dsh(&s_bus);
    TEST_ASSERT_EQUAL(BM_OK, ops->init(100U, 2U));
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(2U, fifo_cb, NULL));
    s_wn = 0U;
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_drdy_irq(cb, NULL));
    static const uint8_t to_drdy[][2] = {{0x25U, 0x10U}, {0x2EU, 0x00U}, {0x23U, 0xC8U}};
    wlog_is(to_drdy, 3U);
    const int16_t raw[3] = {5000, -5000, 16667};
    memcpy(&s_regs[LIS3DSH_OUT_X_L], raw, sizeof raw);
    s_regs[LIS3DSH_FIFO_SRC] = 0x82U;
    bm_acc_on_drdy();
    TEST_ASSERT_EQUAL_UINT32(1U, s_cb_n);
    TEST_ASSERT_EQUAL_INT16(300, s_cb_mg[0]);
    TEST_ASSERT_EQUAL_UINT32(0U, s_fcb_calls);

    /* Data ready again with the FIFO already off: CTRL_REG3 only, as
     * before the FIFO mode existed. */
    s_wn = 0U;
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_drdy_irq(cb, NULL));
    static const uint8_t drdy_only[][2] = {{0x23U, 0xC8U}};
    wlog_is(drdy_only, 1U);

    s_wn = 0U;
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(2U, fifo_cb, NULL));
    static const uint8_t to_fifo[][2] = {{0x23U, 0x48U}, {0x2EU, 0x00U}, {0x25U, 0x74U}, {0x2EU, 0x42U}};
    wlog_is(to_fifo, 4U);
    fifo_push(16667, 0, 0);
    fifo_push(0, 16667, 0);
    bm_acc_on_drdy();
    TEST_ASSERT_EQUAL_UINT32(1U, s_cb_n);
    TEST_ASSERT_EQUAL_UINT32(1U, s_fcb_calls);
    TEST_ASSERT_EQUAL_UINT8(2U, s_fcb_n);
    TEST_ASSERT_EQUAL_INT16(1000, s_fcb_mg[1][1]);

    /* Bursts in flight across a switch are dropped, both ways. */
    bm_acc_set_bus(&s_bus_dma);
    fifo_push(1, 2, 3);
    fifo_push(4, 5, 6);
    bm_acc_on_drdy();
    TEST_ASSERT_TRUE(s_async.pending);
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_drdy_irq(cb, NULL));
    complete_async(BM_OK);
    TEST_ASSERT_EQUAL_UINT32(1U, s_fcb_calls);
    TEST_ASSERT_EQUAL_UINT32(1U, s_cb_n);
    bm_acc_on_drdy();
    TEST_ASSERT_EQUAL_UINT32(7U, s_async.len);
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_fifo(2U, fifo_cb, NULL));
    complete_async(BM_OK);
    TEST_ASSERT_EQUAL_UINT32(1U, s_cb_n);
    TEST_ASSERT_EQUAL_UINT32(1U, s_fcb_calls);

    /* Motion wake then data ready keeps INT2_EN: 0xD8. */
    bm_acc_set_bus(&s_bus);
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_motion_wake(250U));
    TEST_ASSERT_EQUAL_HEX8(0x58U, s_regs[LIS3DSH_CTRL_REG3]);
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_drdy_irq(cb, NULL));
    TEST_ASSERT_EQUAL_HEX8(0xD8U, s_regs[LIS3DSH_CTRL_REG3]);
    TEST_ASSERT_EQUAL_HEX8(0x10U, s_regs[LIS3DSH_CTRL_REG6]);
    TEST_ASSERT_EQUAL_HEX8(0x00U, s_regs[LIS3DSH_FIFO_CTRL]);
}

/* UT-ACC-07: the LIS302DL has no FIFO: enable_fifo is BM_ERR_UNSUPPORTED,
 * touches no register and leaves data ready working. */
static void test_UT_ACC_07_lis302dl_no_fifo(void)
{
    s_lis302dl = true;
    s_regs[0x0F] = 0x3BU;
    const acc_ops_t *ops = bm_acc_probe(NULL);
    TEST_ASSERT_NOT_NULL(ops);
    TEST_ASSERT_EQUAL(BM_OK, ops->init(100U, 2U));
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_drdy_irq(cb, NULL));
    TEST_ASSERT_EQUAL_HEX8(0x04U, s_regs[LIS302DL_CTRL_REG3]);
    const uint32_t x0 = s_xfers;
    TEST_ASSERT_EQUAL(BM_ERR_UNSUPPORTED, ops->enable_fifo(25U, fifo_cb, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_UNSUPPORTED, ops->enable_fifo(0U, NULL, NULL));
    TEST_ASSERT_EQUAL_UINT32(x0, s_xfers);
    s_regs[0x29] = 10U; /* 180 mg */
    bm_acc_on_drdy();
    TEST_ASSERT_EQUAL_UINT32(1U, s_cb_n);
    TEST_ASSERT_EQUAL_INT16(180, s_cb_mg[0]);
    TEST_ASSERT_EQUAL_UINT32(0U, s_fcb_calls);
    TEST_ASSERT_EQUAL(BM_OK, ops->enable_motion_wake(180U));
    TEST_ASSERT_EQUAL_HEX8(0x0CU, s_regs[LIS302DL_CTRL_REG3]); /* wake on INT2, data ready kept */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_ACC_01_backend_selection);
    RUN_TEST(test_UT_ACC_02_conversion);
    RUN_TEST(test_UT_ACC_01_drdy_stall);
    RUN_TEST(test_UT_ACC_03_init_400hz);
    RUN_TEST(test_UT_ACC_04_enable_fifo_sequence);
    RUN_TEST(test_UT_ACC_05_watermark_isr);
    RUN_TEST(test_UT_ACC_05_fifo_stall);
    RUN_TEST(test_UT_ACC_08_missed_edge_drains_below_watermark);
    RUN_TEST(test_UT_ACC_06_drdy_fifo_exclusive);
    RUN_TEST(test_UT_ACC_07_lis302dl_no_fifo);
    return UNITY_END();
}
