/* SPDX-License-Identifier: Apache-2.0 */
/* UT-ACC-01, UT-ACC-02: accelerometer backend selection from WHO_AM_I
 * through a fake bus that replays a register file, and the integer
 * milli-g conversions. */
#include <string.h>

#include "unity.h"

#include "bm_acc.h"

static uint8_t s_regs[128];
static bool s_lis302dl;
static uint32_t s_xfers;

/* SPI framing as the parts define it: address byte (bit 7 read; on the
 * LIS302DL bit 6 enables auto-increment), then data. */
static bm_err_t fake_xfer(const uint8_t *tx, uint8_t *rx, size_t len)
{
    s_xfers++;
    const bool read = (tx[0] & 0x80U) != 0U;
    const bool inc = s_lis302dl ? ((tx[0] & 0x40U) != 0U) : true;
    uint8_t reg = (uint8_t)(tx[0] & (s_lis302dl ? 0x3FU : 0x7FU));
    rx[0] = 0U;
    for (size_t i = 1; i < len; i++) {
        if (read) {
            rx[i] = s_regs[reg];
        } else {
            s_regs[reg] = tx[i];
            rx[i] = 0U;
        }
        if (inc) {
            reg = (uint8_t)((reg + 1U) & 0x7FU);
        }
    }
    return BM_OK;
}

static const bm_acc_bus_t s_bus = {fake_xfer, NULL};

static int16_t s_cb_mg[3];
static uint32_t s_cb_n;
static void cb(const int16_t mg[3], void *ctx)
{
    (void)ctx;
    memcpy(s_cb_mg, mg, sizeof s_cb_mg);
    s_cb_n++;
}

void setUp(void)
{
    memset(s_regs, 0, sizeof s_regs);
    s_lis302dl = false;
    s_xfers = 0U;
    s_cb_n = 0U;
    bm_acc_set_bus(&s_bus);
}

void tearDown(void)
{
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
    TEST_ASSERT_EQUAL_INT16(2286, bm_acc_lis302dl_mg(127));  /* +2.3 g */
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_ACC_01_backend_selection);
    RUN_TEST(test_UT_ACC_02_conversion);
    RUN_TEST(test_UT_ACC_01_drdy_stall);
    return UNITY_END();
}
