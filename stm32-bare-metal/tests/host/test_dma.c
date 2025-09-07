/* SPDX-License-Identifier: Apache-2.0 */
/* UT-DMA-01, UT-DMA-02, UT-DMA-03: configuration order, the assignment table,
 * mode read-back and address checks. */
#include <string.h>

#include "unity.h"

#include "bm_dma.h"
#include "bm_regs.h"
#include "test_support.h"

#define S1 (BM_DMA2_BASE + 0x10U + 1U * 0x18U)

static uint32_t s_buf[16];

void setUp(void)
{
    bm_test_reset();
}

void tearDown(void)
{
}

static const bm_dma_cfg_t k_m2m = {.ctrl = 2U,
                                   .stream = 1U,
                                   .channel = 0U,
                                   .dir = BM_DMA_M2M,
                                   .minc = true,
                                   .pinc = true,
                                   .psize = 4U,
                                   .msize = 4U,
                                   .priority = 1U};

/* UT-DMA-01: disable, wait EN, clear flags, PAR, M0AR, NDTR, FCR, CR. */
static void test_UT_DMA_01_order(void)
{
    uint32_t src[4] = {1, 2, 3, 4};
    TEST_ASSERT_EQUAL(BM_OK, bm_dma_config(&k_m2m, src, s_buf, 4U, NULL, NULL));
    const uint32_t seq[] = {S1 + 0x00U, BM_DMA2_BASE + 0x08U, S1 + 0x08U, S1 + 0x0CU,
                            S1 + 0x04U, S1 + 0x14U,           S1 + 0x00U};
    size_t from = 0;
    for (size_t i = 0; i < sizeof seq / sizeof seq[0]; i++) {
        const long at = bm_fake_log_find(from, seq[i], 0, 0);
        TEST_ASSERT_TRUE_MESSAGE(at >= (long)from, "write order");
        from = (size_t)at + 1U;
    }
    /* Flags for stream 1 sit at bit 6 of LIFCR. */
    const long fl = bm_fake_log_find(0, BM_DMA2_BASE + 0x08U, 0, 0);
    TEST_ASSERT_EQUAL_HEX32(0x3DUL << 6, bm_fake_log((size_t)fl)->value);
    TEST_ASSERT_EQUAL_UINT32(4, bm_fake_get(S1 + 0x04U));
    TEST_ASSERT_EQUAL_HEX32(0, bm_fake_get(S1) & BM_DMA_SCR_EN);
    TEST_ASSERT_EQUAL_HEX32(2UL << BM_DMA_SCR_DIR_Pos, bm_fake_get(S1) & (3UL << BM_DMA_SCR_DIR_Pos));
}

/* UT-DMA-01: the request mapping table has no stream twice. */
static void test_UT_DMA_01_table(void)
{
    TEST_ASSERT_EQUAL(-1, bm_dma_check_assignments(g_bm_dma_assign, BM_DMA_REQ_COUNT));
    bm_dma_assign_t t[BM_DMA_REQ_COUNT];
    memcpy(t, g_bm_dma_assign, sizeof t);
    t[BM_DMA_REQ_ADC1].stream = t[BM_DMA_REQ_SPI1_RX].stream;
    TEST_ASSERT_TRUE(bm_dma_check_assignments(t, BM_DMA_REQ_COUNT) >= 0);
    TEST_ASSERT_EQUAL(1, g_bm_dma_assign[BM_DMA_REQ_USART2_RX].ctrl);
    TEST_ASSERT_EQUAL(5, g_bm_dma_assign[BM_DMA_REQ_USART2_RX].stream);
    TEST_ASSERT_EQUAL(4, g_bm_dma_assign[BM_DMA_REQ_USART2_RX].channel);
}

/* UT-DMA-02: a controller that drops CIRC and HTIE is detected. */
static void test_UT_DMA_02_readback(void)
{
    const bm_dma_cfg_t c = {.ctrl = 1U,
                            .stream = 5U,
                            .channel = 4U,
                            .dir = BM_DMA_P2M,
                            .circular = true,
                            .minc = true,
                            .psize = 1U,
                            .msize = 1U,
                            .half_irq = true};
    TEST_ASSERT_EQUAL(BM_OK, bm_dma_config(&c, (volatile void *)0x40004404UL, s_buf, 8U, NULL, NULL));
    g_test_hw.dma_drop_mode = true;
    TEST_ASSERT_EQUAL(BM_ERR_HW, bm_dma_config(&c, (volatile void *)0x40004404UL, s_buf, 8U, NULL, NULL));
}

/* UT-DMA-03: CCM, flash as a P2M destination, and non-peripheral PAR. */
static void test_UT_DMA_03_addresses(void)
{
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_dma_check_addr(BM_DMA_P2M, 0x40004404UL, 0x10000000UL));
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_dma_check_addr(BM_DMA_P2M, 0x40004404UL, 0x08000000UL));
    TEST_ASSERT_EQUAL(BM_OK, bm_dma_check_addr(BM_DMA_P2M, 0x40004404UL, 0x20001000UL));
    TEST_ASSERT_EQUAL(BM_OK, bm_dma_check_addr(BM_DMA_P2M, 0x40004404UL, 0x2001FFF0UL));
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_dma_check_addr(BM_DMA_P2M, 0x40004404UL, 0x20020000UL));
    TEST_ASSERT_EQUAL(BM_OK, bm_dma_check_addr(BM_DMA_M2P, 0x40004404UL, 0x08001000UL));
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_dma_check_addr(BM_DMA_M2P, 0x40004404UL, 0x10000100UL));
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_dma_check_addr(BM_DMA_P2M, 0x20000000UL, 0x20001000UL));
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_dma_check_addr(BM_DMA_M2M, 0x20000000UL, 0x10000000UL));
    TEST_ASSERT_EQUAL(BM_OK, bm_dma_check_addr(BM_DMA_M2M, 0x08000000UL, 0x20000000UL));
    /* Through bm_dma_config too: a CCM buffer is refused. */
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR,
                      bm_dma_config(&k_m2m, (void *)0x20000000UL, (void *)0x10000000UL, 4U, NULL, NULL));
    /* Memory to memory only on DMA2 and never circular. */
    bm_dma_cfg_t c = k_m2m;
    c.ctrl = 1U;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_dma_config(&c, s_buf, s_buf, 4U, NULL, NULL));
}

static int s_events[3];
static void cb(bm_dma_event_t ev, void *ctx)
{
    (void)ctx;
    s_events[ev]++;
}

/* BM-DMA-02: flags read, cleared and reported; errors counted. */
static void test_UT_DMA_02_irq_flags(void)
{
    memset(s_events, 0, sizeof s_events);
    uint32_t src[4] = {0};
    TEST_ASSERT_EQUAL(BM_OK, bm_dma_config(&k_m2m, src, s_buf, 4U, cb, NULL));
    bm_fake_put(BM_DMA2_BASE + 0x00U, (BM_DMA_FLAG_TCIF | BM_DMA_FLAG_TEIF | BM_DMA_FLAG_HTIF) << 6);
    bm_dma_irq(2U, 1U);
    TEST_ASSERT_EQUAL(1, s_events[BM_DMA_EV_DONE]);
    TEST_ASSERT_EQUAL(1, s_events[BM_DMA_EV_HALF]);
    TEST_ASSERT_EQUAL(1, s_events[BM_DMA_EV_ERROR]);
    bm_dma_stream_stats_t st;
    bm_dma_get_stats(2U, 1U, &st);
    TEST_ASSERT_EQUAL(1, st.transfer_errors);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_DMA_01_order);
    RUN_TEST(test_UT_DMA_01_table);
    RUN_TEST(test_UT_DMA_02_readback);
    RUN_TEST(test_UT_DMA_03_addresses);
    RUN_TEST(test_UT_DMA_02_irq_flags);
    return UNITY_END();
}
