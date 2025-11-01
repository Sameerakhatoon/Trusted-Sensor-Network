/* SPDX-License-Identifier: Apache-2.0 */
/* UT-SPI-01, UT-SPI-02: path selection (polled up to 8 bytes, DMA above or
 * on request), BUSY for a second caller, the end-of-transfer order (last
 * RXNE, TXE, BSY before CS rises) and the OVR clear sequence (DR then SR). */
#include <string.h>

#include "unity.h"

#include "bm_dma.h"
#include "bm_regs.h"
#include "bm_spi.h"
#include "test_support.h"

#define SPI_SR     (BM_SPI1_BASE + 0x08U)
#define SPI_DR     (BM_SPI1_BASE + 0x0CU)
#define SPI_CR1    (BM_SPI1_BASE + 0x00U)
#define GPIOE_BSRR (BM_GPIOA_BASE + 4U * BM_GPIO_STRIDE + 0x18U)
#define DMA2_LISR  (BM_DMA2_BASE + 0x00U)
#define DMA2_LIFCR (BM_DMA2_BASE + 0x08U)
#define S2_CR      (BM_DMA2_BASE + 0x10U + 2U * 0x18U)
#define S3_CR      (BM_DMA2_BASE + 0x10U + 3U * 0x18U)

static const bm_spi_dev_t s_dev = {BM_PORT_E, 3U, 1U, 1U, 16U, 0U, 0U};

static int s_bsy_left;        /* SR reads that still show BSY */
static bool s_bsy_seen_at_cs; /* BSY still set when CS rose */
static bool s_cs_released;
static char s_seq[64]; /* order of DR ('D') and SR ('S') reads */
static size_t s_seq_n;
static uint32_t s_ovr;        /* OVR shown until DR then SR are read */
static bool s_ovr_pending;    /* raise OVR after the next DR read */
static bool s_dr_read_in_ovr; /* DR was read while OVR was set */
static uint8_t s_dr_val;

static void read_hook(uint32_t addr, uint32_t *value)
{
    if (addr == SPI_SR) {
        uint32_t v = BM_SPI_SR_TXE | BM_SPI_SR_RXNE | s_ovr;
        if (s_bsy_left > 0) {
            v |= BM_SPI_SR_BSY;
            s_bsy_left--;
        }
        *value = v;
        if (s_seq_n < sizeof s_seq - 1U) {
            s_seq[s_seq_n++] = 'S';
        }
        if (s_dr_read_in_ovr) {
            s_ovr = 0U; /* RM0090: OVR cleared by a DR read then an SR read */
            s_dr_read_in_ovr = false;
        }
    } else if (addr == SPI_DR) {
        *value = s_dr_val++;
        s_bsy_left = 2; /* the last bit is still shifting */
        s_dr_read_in_ovr = (s_ovr != 0U);
        if (s_ovr_pending) {
            s_ovr = BM_SPI_SR_OVR; /* a byte arrived after this one was read */
            s_ovr_pending = false;
        }
        if (s_seq_n < sizeof s_seq - 1U) {
            s_seq[s_seq_n++] = 'D';
        }
    } else {
        /* plain memory */
    }
}

static void write_hook(uint32_t addr, uint32_t value)
{
    bm_test_basic_write_hook(addr, value);
    if ((addr == GPIOE_BSRR) && ((value & (1UL << 3)) != 0U)) {
        s_cs_released = true;
        s_bsy_seen_at_cs = (s_bsy_left > 0);
    } else if (addr == DMA2_LIFCR) {
        bm_fake_put(DMA2_LISR, bm_fake_get(DMA2_LISR) & ~value);
    } else {
        /* plain memory */
    }
}

static bm_err_t s_cb_status;
static int s_cb_n;
static void cb(bm_err_t st, void *ctx)
{
    (void)ctx;
    s_cb_status = st;
    s_cb_n++;
}

void setUp(void)
{
    bm_test_reset();
    bm_fake_set_read_hook(read_hook);
    bm_fake_set_write_hook(write_hook);
    s_bsy_left = 0;
    s_bsy_seen_at_cs = false;
    s_cs_released = false;
    s_seq_n = 0U;
    s_ovr = 0U;
    s_ovr_pending = false;
    s_dr_read_in_ovr = false;
    s_dr_val = 0x10U;
    s_cb_n = 0;
    TEST_ASSERT_EQUAL(BM_OK, bm_spi_init());
}

void tearDown(void)
{
}

static void complete_dma_rx(void)
{
    /* stream 2 flags sit at bit 16 of LISR */
    bm_fake_put(DMA2_LISR, BM_DMA_FLAG_TCIF << 16);
    bm_dma_irq(2U, 2U);
}

/* UT-SPI-01: path by length and force_dma; BUSY for a second caller. */
static void test_UT_SPI_01_paths_and_busy(void)
{
    TEST_ASSERT_FALSE(bm_spi_uses_dma(8U));
    TEST_ASSERT_TRUE(bm_spi_uses_dma(9U));
    uint8_t tx[16] = {0x8F, 0};
    uint8_t rx[16];
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_OK, bm_spi_xfer(&s_dev, tx, rx, 2U, NULL, NULL));
    TEST_ASSERT_EQUAL(0, (int)bm_fake_log_writes_to(S2_CR)); /* polled: no DMA */
    TEST_ASSERT_EQUAL_HEX8(0x11U, rx[1]);
    TEST_ASSERT_EQUAL_HEX32(BM_SPI_CR1_MSTR | BM_SPI_CR1_SSM | BM_SPI_CR1_SSI | (3UL << BM_SPI_CR1_BR_Pos) |
                                BM_SPI_CR1_CPOL | BM_SPI_CR1_CPHA,
                            bm_fake_log((size_t)bm_fake_log_find(0, SPI_CR1, 0, 0))->value);

    /* 12 bytes with a callback: DMA, returns at once, BUSY until done */
    TEST_ASSERT_EQUAL(BM_OK, bm_spi_xfer(&s_dev, tx, rx, 12U, cb, NULL));
    TEST_ASSERT_TRUE(bm_fake_log_writes_to(S2_CR) > 0U);
    TEST_ASSERT_TRUE(bm_fake_log_writes_to(S3_CR) > 0U);
    TEST_ASSERT_TRUE(bm_spi_busy());
    TEST_ASSERT_EQUAL(BM_ERR_BUSY, bm_spi_xfer(&s_dev, tx, rx, 2U, NULL, NULL));
    bm_spi_stats_t st;
    bm_spi_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(1U, st.busy_rejects);
    complete_dma_rx();
    TEST_ASSERT_EQUAL(1, s_cb_n);
    TEST_ASSERT_EQUAL(BM_OK, s_cb_status);
    TEST_ASSERT_FALSE(bm_spi_busy());

    /* 7 bytes forced onto DMA (the accelerometer burst) */
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_OK, bm_spi_xfer_ex(&s_dev, tx, rx, 7U, cb, NULL, true));
    TEST_ASSERT_TRUE(bm_fake_log_writes_to(S2_CR) > 0U);
    complete_dma_rx();
    TEST_ASSERT_EQUAL(2, s_cb_n);

    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_spi_xfer(&s_dev, tx, rx, 0U, NULL, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_spi_xfer(&s_dev, tx, rx, BM_SPI_DMA_MAX + 1U, NULL, NULL));
    const bm_spi_dev_t bad = {BM_PORT_E, 3U, 1U, 1U, 3U, 0U, 0U};
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_spi_xfer(&bad, tx, rx, 2U, NULL, NULL));
    TEST_ASSERT_FALSE(bm_spi_busy());
}

/* UT-SPI-02: CS rises only after BSY is clear; OVR is cleared by reading DR
 * then SR and reported. */
static void test_UT_SPI_02_end_sequence(void)
{
    uint8_t tx[3] = {0x8F, 0, 0};
    uint8_t rx[3];
    TEST_ASSERT_EQUAL(BM_OK, bm_spi_xfer(&s_dev, tx, rx, 3U, NULL, NULL));
    TEST_ASSERT_TRUE(s_cs_released);
    TEST_ASSERT_FALSE(s_bsy_seen_at_cs);
    /* every byte written is read back: D appears three times */
    size_t d = 0;
    for (size_t i = 0; i < s_seq_n; i++) {
        d += (s_seq[i] == 'D') ? 1U : 0U;
    }
    TEST_ASSERT_EQUAL(3, (int)d);
    TEST_ASSERT_TRUE((bm_fake_get(SPI_CR1) & BM_SPI_CR1_SPE) == 0U); /* disabled after */

    /* OVR at the end of a transfer */
    s_seq_n = 0U;
    s_ovr_pending = true;
    TEST_ASSERT_EQUAL(BM_ERR_OVR, bm_spi_xfer(&s_dev, tx, rx, 1U, NULL, NULL));
    TEST_ASSERT_EQUAL(0U, s_ovr);
    bm_spi_stats_t st;
    bm_spi_get_stats(&st);
    TEST_ASSERT_TRUE(st.overruns >= 1U);
    /* the OVR clear is a DR read followed by an SR read */
    s_seq[s_seq_n] = '\0';
    TEST_ASSERT_NOT_NULL(strstr(s_seq, "DS"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_SPI_01_paths_and_busy);
    RUN_TEST(test_UT_SPI_02_end_sequence);
    return UNITY_END();
}
