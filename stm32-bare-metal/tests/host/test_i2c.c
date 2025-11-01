/* SPDX-License-Identifier: Apache-2.0 */
/* UT-I2C-01 to UT-I2C-05: timing, the interrupt state machine driven by a
 * simulated SR1 event sequence, the deadline and recovery ladder, the bus
 * clear against a wired-AND bus model, and the lock hooks. */
#include <string.h>

#include "unity.h"

#include "bm_clock.h"
#include "bm_i2c.h"
#include "bm_regs.h"
#include "test_support.h"

#define I2C(o)       (BM_I2C1_BASE + (o))
#define CR1          I2C(0x00U)
#define CR2          I2C(0x04U)
#define DR           I2C(0x10U)
#define SR1          I2C(0x14U)
#define SR2          I2C(0x18U)
#define CCR          I2C(0x1CU)
#define TRISE        I2C(0x20U)
#define GPIOB_IDR    (BM_GPIOA_BASE + BM_GPIO_STRIDE + 0x10U)
#define GPIOB_BSRR   (BM_GPIOA_BASE + BM_GPIO_STRIDE + 0x18U)
#define RCC_APB1RSTR (BM_RCC_BASE + 0x20U)

static uint8_t s_drv;
static bm_err_t s_status;
static int s_done;

static void read_hook(uint32_t addr, uint32_t *value)
{
    if (addr == DR) {
        *value = s_drv++;
    }
}

static void cb(bm_err_t st, void *ctx)
{
    (void)ctx;
    s_status = st;
    s_done++;
}

static void lines(bool scl, bool sda)
{
    bm_fake_put(GPIOB_IDR, (scl ? (1UL << 6) : 0U) | (sda ? (1UL << 9) : 0U));
}

static void ev(uint32_t sr1)
{
    bm_fake_put(SR1, sr1);
    bm_i2c_ev_isr();
}

static void er(uint32_t sr1)
{
    bm_fake_put(SR1, sr1);
    bm_i2c_er_isr();
}

static uint32_t last_dr_write(void)
{
    uint32_t v = 0xFFFFFFFFUL;
    for (size_t i = 0; i < bm_fake_log_count(); i++) {
        if (bm_fake_log(i)->addr == DR) {
            v = bm_fake_log(i)->value;
        }
    }
    return v;
}

void setUp(void)
{
    bm_test_reset();
    TEST_ASSERT_EQUAL(BM_CLK_OK, bm_clock_init());
    bm_fake_set_read_hook(read_hook);
    lines(true, true);
    s_drv = 0xA0U;
    s_done = 0;
    s_status = BM_ERR_STATE;
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_init(BM_I2C_FAST_400K));
}

void tearDown(void)
{
}

/* UT-I2C-01: CCR and TRISE at 42 MHz. */
static void test_UT_I2C_01_timing(void)
{
    uint32_t ccr = 0U;
    uint32_t trise = 0U;
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_timing(42U, BM_I2C_FAST_400K, &ccr, &trise));
    TEST_ASSERT_EQUAL_UINT32(35U, ccr);
    TEST_ASSERT_EQUAL_UINT32(13U, trise);
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_timing(42U, BM_I2C_STANDARD_88K, &ccr, &trise));
    TEST_ASSERT_EQUAL_UINT32(239U, ccr); /* 42 MHz / (2 x 239) = 87.87 kHz */
    TEST_ASSERT_EQUAL_UINT32(43U, trise);
    TEST_ASSERT_EQUAL_HEX32(35U | BM_I2C_CCR_FS, bm_fake_get(CCR));
    TEST_ASSERT_EQUAL_UINT32(13U, bm_fake_get(TRISE));
    TEST_ASSERT_EQUAL_UINT32(42U, bm_fake_get(CR2) & BM_I2C_CR2_FREQ_Msk);
}

/* UT-I2C-02: writes, 1, 2, 3 and N byte reads, repeated START, NACKs and
 * a spurious BERR, following the RM0090 master procedures. */
static void test_UT_I2C_02_state_machine(void)
{
    /* write two bytes */
    const uint8_t w[3] = {0x11, 0x22, 0x33};
    bm_i2c_xfer_t x = {.addr7 = 0x76U, .wr = w, .wr_len = 2U};
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_xfer_async(&x, cb, NULL));
    TEST_ASSERT_TRUE(bm_fake_get(CR1) & BM_I2C_CR1_START);
    ev(BM_I2C_SR1_SB);
    TEST_ASSERT_EQUAL_HEX32(0xECU, last_dr_write());
    ev(BM_I2C_SR1_ADDR);
    TEST_ASSERT_TRUE(bm_fake_reads_of(SR2) >= 1U);
    ev(BM_I2C_SR1_TXE);
    TEST_ASSERT_EQUAL_HEX32(0x11U, last_dr_write());
    ev(BM_I2C_SR1_TXE);
    TEST_ASSERT_EQUAL_HEX32(0x22U, last_dr_write());
    ev(BM_I2C_SR1_TXE);
    TEST_ASSERT_FALSE(bm_fake_get(CR2) & BM_I2C_CR2_ITBUFEN); /* wait for BTF only */
    ev(BM_I2C_SR1_BTF | BM_I2C_SR1_TXE);
    TEST_ASSERT_TRUE(bm_fake_get(CR1) & BM_I2C_CR1_STOP);
    TEST_ASSERT_EQUAL(1, s_done);
    TEST_ASSERT_EQUAL(BM_OK, s_status);

    /* read one byte: ACK = 0, clear ADDR, STOP = 1, then RXNE */
    uint8_t r[8] = {0};
    bm_fake_put(CR1, BM_I2C_CR1_PE);
    x = (bm_i2c_xfer_t){.addr7 = 0x76U, .rd = r, .rd_len = 1U};
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_xfer_async(&x, cb, NULL));
    ev(BM_I2C_SR1_SB);
    TEST_ASSERT_EQUAL_HEX32(0xEDU, last_dr_write());
    ev(BM_I2C_SR1_ADDR);
    TEST_ASSERT_FALSE(bm_fake_get(CR1) & BM_I2C_CR1_ACK);
    TEST_ASSERT_TRUE(bm_fake_get(CR1) & BM_I2C_CR1_STOP);
    s_drv = 0x5AU;
    ev(BM_I2C_SR1_RXNE);
    TEST_ASSERT_EQUAL(2, s_done);
    TEST_ASSERT_EQUAL_HEX8(0x5AU, r[0]);

    /* read two bytes: POS = 1 and ACK = 0 before ADDR is cleared, then BTF */
    bm_fake_put(CR1, BM_I2C_CR1_PE);
    x.rd_len = 2U;
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_xfer_async(&x, cb, NULL));
    ev(BM_I2C_SR1_SB);
    ev(BM_I2C_SR1_ADDR);
    TEST_ASSERT_TRUE(bm_fake_get(CR1) & BM_I2C_CR1_POS);
    TEST_ASSERT_FALSE(bm_fake_get(CR1) & BM_I2C_CR1_ACK);
    TEST_ASSERT_FALSE(bm_fake_get(CR2) & BM_I2C_CR2_ITBUFEN);
    s_drv = 0x10U;
    ev(BM_I2C_SR1_BTF | BM_I2C_SR1_RXNE);
    TEST_ASSERT_TRUE(bm_fake_get(CR1) & BM_I2C_CR1_STOP);
    TEST_ASSERT_FALSE(bm_fake_get(CR1) & BM_I2C_CR1_POS); /* restored */
    TEST_ASSERT_EQUAL(3, s_done);
    TEST_ASSERT_EQUAL_HEX8(0x10U, r[0]);
    TEST_ASSERT_EQUAL_HEX8(0x11U, r[1]);

    /* read three and five bytes: ACK until N-3, then the BTF procedure */
    for (size_t n = 3U; n <= 5U; n += 2U) {
        bm_fake_put(CR1, BM_I2C_CR1_PE);
        memset(r, 0, sizeof r);
        x.rd_len = n;
        TEST_ASSERT_EQUAL(BM_OK, bm_i2c_xfer_async(&x, cb, NULL));
        ev(BM_I2C_SR1_SB);
        ev(BM_I2C_SR1_ADDR);
        TEST_ASSERT_TRUE(bm_fake_get(CR1) & BM_I2C_CR1_ACK);
        s_drv = 0x30U;
        for (size_t k = 0; k + 3U < n; k++) {
            ev(BM_I2C_SR1_RXNE);
        }
        TEST_ASSERT_FALSE(bm_fake_get(CR2) & BM_I2C_CR2_ITBUFEN);
        ev(BM_I2C_SR1_BTF | BM_I2C_SR1_RXNE); /* N-2 in DR, N-1 shifting */
        TEST_ASSERT_FALSE(bm_fake_get(CR1) & BM_I2C_CR1_ACK);
        TEST_ASSERT_FALSE(bm_fake_get(CR1) & BM_I2C_CR1_STOP);
        ev(BM_I2C_SR1_BTF | BM_I2C_SR1_RXNE);
        TEST_ASSERT_TRUE(bm_fake_get(CR1) & BM_I2C_CR1_STOP);
        for (size_t k = 0; k < n; k++) {
            TEST_ASSERT_EQUAL_HEX8(0x30U + k, r[k]);
        }
        TEST_ASSERT_EQUAL(BM_OK, s_status);
    }
    const int done_before = s_done;

    /* write one register address, repeated START, read two */
    bm_fake_put(CR1, BM_I2C_CR1_PE);
    x = (bm_i2c_xfer_t){.addr7 = 0x76U, .wr = w, .wr_len = 1U, .rd = r, .rd_len = 2U};
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_xfer_async(&x, cb, NULL));
    ev(BM_I2C_SR1_SB);
    TEST_ASSERT_EQUAL_HEX32(0xECU, last_dr_write());
    ev(BM_I2C_SR1_ADDR);
    ev(BM_I2C_SR1_TXE);
    ev(BM_I2C_SR1_TXE);
    bm_fake_put(CR1, BM_I2C_CR1_PE);
    ev(BM_I2C_SR1_BTF | BM_I2C_SR1_TXE);
    TEST_ASSERT_TRUE(bm_fake_get(CR1) & BM_I2C_CR1_START); /* repeated START, no STOP */
    TEST_ASSERT_FALSE(bm_fake_get(CR1) & BM_I2C_CR1_STOP);
    ev(BM_I2C_SR1_SB);
    TEST_ASSERT_EQUAL_HEX32(0xEDU, last_dr_write());
    ev(BM_I2C_SR1_ADDR);
    s_drv = 0x77U;
    ev(BM_I2C_SR1_BTF);
    TEST_ASSERT_EQUAL(done_before + 1, s_done);
    TEST_ASSERT_EQUAL_HEX8(0x77U, r[0]);
    TEST_ASSERT_EQUAL_HEX8(0x78U, r[1]);

    /* address NACK: STOP, BM_ERR_NACK */
    bm_i2c_stats_t st0;
    bm_i2c_get_stats(&st0);
    bm_fake_put(CR1, BM_I2C_CR1_PE);
    x = (bm_i2c_xfer_t){.addr7 = 0x55U, .rd = r, .rd_len = 1U};
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_xfer_async(&x, cb, NULL));
    ev(BM_I2C_SR1_SB);
    er(BM_I2C_SR1_AF);
    TEST_ASSERT_EQUAL(BM_ERR_NACK, s_status);
    TEST_ASSERT_TRUE(bm_fake_get(CR1) & BM_I2C_CR1_STOP);
    TEST_ASSERT_FALSE(bm_i2c_busy());

    /* data NACK after the slave accepted one byte; spurious BERR first */
    bm_fake_put(CR1, BM_I2C_CR1_PE);
    x = (bm_i2c_xfer_t){.addr7 = 0x76U, .wr = w, .wr_len = 3U};
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_xfer_async(&x, cb, NULL));
    ev(BM_I2C_SR1_SB);
    er(BM_I2C_SR1_BERR); /* ES0182 2.10.1: count and continue */
    TEST_ASSERT_TRUE(bm_i2c_busy());
    ev(BM_I2C_SR1_ADDR);
    ev(BM_I2C_SR1_TXE);
    ev(BM_I2C_SR1_TXE);
    er(BM_I2C_SR1_AF);
    TEST_ASSERT_EQUAL(BM_ERR_NACK, s_status);
    bm_i2c_stats_t st;
    bm_i2c_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(st0.nacks + 2U, st.nacks);
    TEST_ASSERT_EQUAL_UINT32(st0.berr + 1U, st.berr);
    TEST_ASSERT_EQUAL_UINT32(1U, st.data_nack_accepted);
    /* no recovery for a NACK */
    TEST_ASSERT_EQUAL_UINT32(st0.swrst_recoveries, st.swrst_recoveries);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_i2c_xfer_async(NULL, cb, NULL));
}

/* ---- wired-AND bus model for UT-I2C-04 ---- */
static bool s_m_scl;
static bool s_m_sda;
static int s_hold; /* rising SCL edges until the slave releases SDA */
static bool s_scl_stuck;
static int s_rises;
static int s_falls;
static bool s_stop_seen;

static void m_scl(bool high)
{
    if (high && !s_m_scl) {
        s_rises++;
        if (s_hold > 0) {
            s_hold--;
        }
    }
    if (!high && s_m_scl) {
        s_falls++;
    }
    s_m_scl = high;
}

static bool sda_line(void)
{
    return s_m_sda && (s_hold == 0);
}

static void m_sda(bool high)
{
    const bool before = sda_line();
    s_m_sda = high;
    if (!before && sda_line() && s_m_scl && !s_scl_stuck) {
        s_stop_seen = true; /* SDA rising while SCL high */
    }
}

static bool m_scl_in(void)
{
    return s_m_scl && !s_scl_stuck;
}

static bool m_sda_in(void)
{
    return sda_line();
}

static void m_delay(uint32_t us)
{
    (void)us;
}

static const bm_i2c_pins_t s_model = {m_scl, m_sda, m_scl_in, m_sda_in, m_delay};

static void model_reset(int hold, bool scl_stuck)
{
    s_m_scl = true;
    s_m_sda = true;
    s_hold = hold;
    s_scl_stuck = scl_stuck;
    s_rises = 0;
    s_falls = 0;
    s_stop_seen = false;
}

/* UT-I2C-04: a slave stuck at every bit position is released within nine
 * pulses and followed by a STOP; a held SCL is reported without pulses. */
static void test_UT_I2C_04_bus_clear(void)
{
    for (int k = 0; k <= 9; k++) {
        model_reset(k, false);
        TEST_ASSERT_EQUAL(BM_OK, bm_i2c_bus_clear(&s_model));
        TEST_ASSERT_TRUE(m_sda_in());
        TEST_ASSERT_TRUE(s_stop_seen);
        TEST_ASSERT_EQUAL(k + 1, s_rises); /* k pulses plus the STOP's rising SCL */
    }
    model_reset(1000, false); /* never lets go */
    TEST_ASSERT_EQUAL(BM_ERR_BUS, bm_i2c_bus_clear(&s_model));
    TEST_ASSERT_EQUAL(10, s_rises); /* 9 pulses, then the STOP attempt */
    model_reset(0, true);
    TEST_ASSERT_EQUAL(BM_ERR_SCL_STUCK, bm_i2c_bus_clear(&s_model));
    TEST_ASSERT_EQUAL(0, s_falls); /* no pulses against a held clock */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_i2c_bus_clear(NULL));
}

static int s_locks;
static int s_unlocks;
static void lock(void)
{
    s_locks++;
}
static void unlock(void)
{
    s_unlocks++;
}

/* UT-I2C-05: lock hooks around blocking transfers; BUSY while active. */
static void test_UT_I2C_05_locks_and_busy(void)
{
    s_locks = 0;
    s_unlocks = 0;
    bm_i2c_set_lock_hooks(lock, unlock);
    uint8_t r = 0U;
    const bm_i2c_xfer_t x = {.addr7 = 0x76U, .rd = &r, .rd_len = 1U, .timeout_ms = 2U};
    /* no interrupts on the host: the blocking wrapper's own bound ends it */
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, bm_i2c_xfer(&x));
    TEST_ASSERT_EQUAL(1, s_locks);
    TEST_ASSERT_EQUAL(1, s_unlocks);
    TEST_ASSERT_FALSE(bm_i2c_busy());
    bm_i2c_set_lock_hooks(NULL, NULL);

    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_xfer_async(&x, cb, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_BUSY, bm_i2c_xfer_async(&x, cb, NULL));
    bm_i2c_stats_t st;
    bm_i2c_get_stats(&st);
    TEST_ASSERT_TRUE(st.busy_rejects >= 1U);
    er(BM_I2C_SR1_AF); /* end it */
    TEST_ASSERT_FALSE(bm_i2c_busy());
}

/* UT-I2C-03: a transfer that never completes times out from the tick and
 * runs the ladder SWRST, bus clear, RCC reset, give-up; then back-off. */
static void test_UT_I2C_03_deadline_ladder(void)
{
    const uint32_t expect[] = {100U, 200U, 400U, 800U, 1600U, 3200U, 5000U, 5000U};
    for (uint32_t a = 0U; a < 8U; a++) {
        TEST_ASSERT_EQUAL_UINT32(expect[a], bm_i2c_backoff_ms(a));
    }
    uint8_t r = 0U;
    const bm_i2c_xfer_t x = {.addr7 = 0x76U, .rd = &r, .rd_len = 1U, .timeout_ms = 5U};
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_xfer_async(&x, cb, NULL));
    lines(true, false); /* a slave now holds SDA low */
    bm_fake_log_clear();
    for (uint32_t t = 0U; t < 4U; t++) {
        bm_i2c_tick(t);
    }
    TEST_ASSERT_EQUAL(0, s_done);
    bm_i2c_tick(4U);
    TEST_ASSERT_EQUAL(1, s_done);
    TEST_ASSERT_EQUAL(BM_ERR_TIMEOUT, s_status);
    const long swrst = bm_fake_log_find(0, CR1, BM_I2C_CR1_SWRST, BM_I2C_CR1_SWRST);
    const long clear = bm_fake_log_find((size_t)(swrst < 0 ? 0 : swrst), GPIOB_BSRR, 0, 0);
    const long rccrst = bm_fake_log_find(0, RCC_APB1RSTR, BM_RCC_APB1RSTR_I2C1RST, BM_RCC_APB1RSTR_I2C1RST);
    TEST_ASSERT_TRUE(swrst >= 0 && clear > swrst && rccrst > clear);
    bm_i2c_stats_t st;
    bm_i2c_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT8(1U, st.faulted);
    TEST_ASSERT_TRUE(st.give_ups >= 1U);
    TEST_ASSERT_EQUAL(BM_ERR_BUS, bm_i2c_xfer_async(&x, cb, NULL)); /* refused while faulted */

    /* first retry after 100 ms: still stuck, next wait is 200 ms */
    const uint32_t give0 = st.give_ups;
    for (uint32_t t = 0U; t < 99U; t++) {
        bm_i2c_tick(t);
    }
    bm_i2c_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(give0, st.give_ups);
    bm_i2c_tick(99U);
    bm_i2c_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(give0 + 1U, st.give_ups);
    /* the slave lets go; the retry after 200 ms succeeds */
    lines(true, true);
    for (uint32_t t = 0U; t < 199U; t++) {
        bm_i2c_tick(t);
    }
    bm_i2c_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT8(1U, st.faulted);
    bm_i2c_tick(199U);
    bm_i2c_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT8(0U, st.faulted);
    TEST_ASSERT_EQUAL(BM_OK, bm_i2c_xfer_async(&x, cb, NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_I2C_01_timing);
    RUN_TEST(test_UT_I2C_02_state_machine);
    RUN_TEST(test_UT_I2C_04_bus_clear);
    RUN_TEST(test_UT_I2C_05_locks_and_busy);
    RUN_TEST(test_UT_I2C_03_deadline_ladder);
    return UNITY_END();
}
