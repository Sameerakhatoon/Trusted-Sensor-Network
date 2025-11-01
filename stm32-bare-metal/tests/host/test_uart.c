/* SPDX-License-Identifier: Apache-2.0 */
/* UT-UART-01, UT-UART-02, UT-UART-03: BRR, the DMA reception position logic
 * and TX chunking. The DMA is simulated: bytes are written into the driver's
 * receive buffer and NDTR is set through the register fake. */
#include <string.h>

#include "unity.h"

#include "bm_dma.h"
#include "bm_uart.h"
#include "bm_regs.h"
#include "test_support.h"

#define S5    (BM_DMA1_BASE + 0x10U + 5U * 0x18U)
#define S6    (BM_DMA1_BASE + 0x10U + 6U * 0x18U)
#define HISR  (BM_DMA1_BASE + 0x04U)
#define HIFCR (BM_DMA1_BASE + 0x0CU)
#define RXBUF BM_UART_RX_BUF_SIZE

static uint8_t s_got[8192];
static size_t s_got_n;
static uint8_t *s_rxbuf; /* the driver's DMA buffer, learnt from the first delivery */
static uint32_t s_pos;   /* simulated DMA write position */
static uint8_t s_next;   /* next byte value the "line" sends */

static void hook(uint32_t addr, uint32_t value)
{
    bm_test_basic_write_hook(addr, value);
    if (addr == HIFCR) {
        bm_fake_put(HISR, bm_fake_get(HISR) & ~value);
    }
}

static void rx_cb(const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    if (s_rxbuf == NULL) {
        s_rxbuf = (uint8_t *)(uintptr_t)data; /* first delivery starts at offset 0 */
    }
    TEST_ASSERT_TRUE(s_got_n + len <= sizeof s_got);
    memcpy(&s_got[s_got_n], data, len);
    s_got_n += len;
}

static void set_ndtr(uint32_t pos)
{
    bm_fake_put(S5 + 0x04U, RXBUF - (pos % RXBUF));
}

/* The DMA writes n bytes; HT and TC flags are raised as boundaries pass. The
 * interrupt is not run here, so a test decides when it fires. */
static uint32_t dma_write(uint32_t n)
{
    uint32_t flags = 0;
    for (uint32_t i = 0; i < n; i++) {
        s_rxbuf[s_pos] = s_next++;
        s_pos++;
        if (s_pos == RXBUF / 2U) {
            flags |= BM_DMA_FLAG_HTIF;
        }
        if (s_pos == RXBUF) {
            flags |= BM_DMA_FLAG_TCIF;
            s_pos = 0;
        }
    }
    set_ndtr(s_pos);
    return flags;
}

static void dma_isr(uint32_t flags)
{
    bm_fake_put(HISR, bm_fake_get(HISR) | (flags << 6)); /* stream 5 flag offset 6 */
    bm_dma_irq(1U, 5U);
}

static void check_stream(size_t n)
{
    TEST_ASSERT_EQUAL_size_t(n, s_got_n);
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_HEX8((uint8_t)i, s_got[i]);
    }
}

void setUp(void)
{
    bm_test_reset();
    bm_fake_set_write_hook(hook);
    s_got_n = 0;
    s_rxbuf = NULL;
    s_pos = 0;
    s_next = 0;
    const bm_uart_cfg_t cfg = {115200U};
    TEST_ASSERT_EQUAL(BM_OK, bm_uart_init(&cfg, rx_cb, NULL));
    set_ndtr(0);
    /* Learn the buffer address: one byte arrives (its value is overwritten). */
    set_ndtr(1);
    bm_uart_rx_process();
    TEST_ASSERT_NOT_NULL(s_rxbuf);
    s_got_n = 0;
    s_pos = 1;
    s_rxbuf[0] = 0xEE;
    /* Restart the stream as if from scratch: realign so byte 0 of the test
     * sequence goes to offset 1 and is the first delivered. */
}

void tearDown(void)
{
}

/* UT-UART-01: BRR for 9600 to 921600 at 42 MHz; > 2 % refused. */
static void test_UT_UART_01_brr(void)
{
    static const struct {
        uint32_t baud, brr;
    } t[] = {{9600, 0x1117},  {19200, 0x88C}, {38400, 0x446}, {57600, 0x2D9},
             {115200, 0x16D}, {230400, 0xB6}, {460800, 0x5B}, {921600, 0x2E}};
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        uint32_t brr = 0, ppm = 0;
        TEST_ASSERT_EQUAL(BM_OK, bm_uart_brr(42000000UL, t[i].baud, &brr, &ppm));
        TEST_ASSERT_EQUAL_HEX32(t[i].brr, brr);
        TEST_ASSERT_TRUE(ppm < 20000U);
    }
    uint32_t brr = 0, ppm = 0;
    TEST_ASSERT_EQUAL(BM_OK, bm_uart_brr(42000000UL, 115200U, &brr, &ppm));
    /* BRR 0x16D = 22 + 13/16: 42 MHz / (16 x 22.8125) = 115068 baud, an
     * error of 0.11 %. (The spec's text gives 115191 baud and under 0.01 %;
     * the arithmetic gives 0.11 %, still far inside the 2 % limit.) */
    TEST_ASSERT_TRUE(ppm > 1000U && ppm < 1300U);
    TEST_ASSERT_EQUAL(BM_OK, bm_uart_brr(42000000UL, 921600U, &brr, &ppm));
    TEST_ASSERT_TRUE(ppm > 9000U && ppm < 10000U);                                /* 913043 baud, 0.93 % */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_uart_brr(1000000UL, 57600U, &brr, &ppm)); /* 8 % off */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_uart_brr(42000000UL, 3000000U, &brr, &ppm));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_uart_brr(42000000UL, 0U, &brr, &ppm));
}

/* UT-UART-02: IDLE, HT, TC and the poll deliver every byte exactly once. */
static void test_UT_UART_02_exactly_once(void)
{
    (void)dma_write(10);
    bm_uart_rx_process(); /* IDLE */
    bm_uart_poll();       /* 1 ms poll at the same position */
    bm_uart_rx_process();
    check_stream(10);
    uint32_t f = dma_write(300); /* crosses the half */
    bm_uart_poll();
    dma_isr(f); /* HT arrives after the poll already delivered */
    check_stream(310);
    f = dma_write(250); /* crosses the end and wraps */
    dma_isr(f);
    bm_uart_poll();
    check_stream(560);
    f = dma_write(1);
    bm_uart_rx_process();
    check_stream(561);
    bm_uart_stats_t st;
    bm_uart_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(0, st.rx_dropped);
    TEST_ASSERT_EQUAL_UINT8(1, st.rx_circular);
}

/* UT-UART-02: many small writes with interrupts at every boundary. */
static void test_UT_UART_02_wrap_many(void)
{
    size_t total = 0;
    for (int i = 0; i < 40; i++) {
        const uint32_t n = 37U + (uint32_t)i;
        const uint32_t f = dma_write(n);
        total += n;
        if (f != 0U) {
            dma_isr(f);
        }
        if ((i % 3) == 0) {
            bm_uart_rx_process();
        }
    }
    bm_uart_poll();
    check_stream(total);
}

/* UT-UART-02: interrupts held off for more than a buffer: lap counted. */
static void test_UT_UART_02_lapped(void)
{
    (void)dma_write(20);
    bm_uart_rx_process();
    check_stream(20);
    const uint32_t f = dma_write(RXBUF + 40U); /* one full lap and 40 bytes */
    dma_isr(f);                                /* HT and TC both pending */
    bm_uart_stats_t st;
    bm_uart_get_stats(&st);
    TEST_ASSERT_TRUE(st.rx_dropped >= RXBUF);
}

/* UT-UART-03: contiguous chunks, continuation on TC, never blocks. */
static void test_UT_UART_03_tx_chunks(void)
{
    static uint8_t data[2000];
    memset(data, 0x5A, sizeof data);
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL_size_t(1000, bm_uart_write(data, 1000));
    TEST_ASSERT_EQUAL_UINT32(1000, bm_fake_get(S6 + 0x04U));
    const uint32_t m0a = bm_fake_get(S6 + 0x0CU);
    /* A second write while busy is queued, not started. */
    TEST_ASSERT_EQUAL_size_t(24, bm_uart_write(data, 24));
    TEST_ASSERT_EQUAL_UINT32(1000, bm_fake_get(S6 + 0x04U));
    /* More than the free space: accepted count returned, nothing waits. */
    TEST_ASSERT_EQUAL_size_t(0, bm_uart_write(data, 2000));
    bm_fake_put(HISR, BM_DMA_FLAG_TCIF << 16); /* stream 6 offset 16 */
    bm_dma_irq(1U, 6U);
    TEST_ASSERT_EQUAL_UINT32(24, bm_fake_get(S6 + 0x04U)); /* to the end of the ring */
    TEST_ASSERT_EQUAL_UINT32(m0a + 1000U, bm_fake_get(S6 + 0x0CU));
    TEST_ASSERT_EQUAL_size_t(100, bm_uart_write(data, 100)); /* wraps in the ring */
    bm_fake_put(HISR, BM_DMA_FLAG_TCIF << 16);
    bm_dma_irq(1U, 6U);
    TEST_ASSERT_EQUAL_UINT32(100, bm_fake_get(S6 + 0x04U));
    TEST_ASSERT_EQUAL_UINT32(m0a, bm_fake_get(S6 + 0x0CU));
    bm_fake_put(HISR, BM_DMA_FLAG_TCIF << 16);
    bm_dma_irq(1U, 6U);
    bm_uart_stats_t st;
    bm_uart_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(1124, st.tx_bytes);
    TEST_ASSERT_EQUAL_UINT32(2000, st.tx_dropped);
}

/* UT-UART-03 and BM-UART-05: errors counted and cleared by SR then DR. */
static void test_UT_UART_03_error_flags(void)
{
    bm_fake_put(BM_USART2_BASE + 0x00U, BM_USART_SR_ORE | BM_USART_SR_FE | BM_USART_SR_IDLE);
    const size_t dr_reads = bm_fake_reads_of(BM_USART2_BASE + 0x04U);
    bm_uart_usart_isr();
    bm_uart_stats_t st;
    bm_uart_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(1, st.overrun);
    TEST_ASSERT_EQUAL_UINT32(1, st.framing);
    TEST_ASSERT_EQUAL_UINT32(1, st.idle_events);
    TEST_ASSERT_EQUAL_size_t(dr_reads + 1U, bm_fake_reads_of(BM_USART2_BASE + 0x04U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_UART_01_brr);
    RUN_TEST(test_UT_UART_02_exactly_once);
    RUN_TEST(test_UT_UART_02_wrap_many);
    RUN_TEST(test_UT_UART_02_lapped);
    RUN_TEST(test_UT_UART_03_tx_chunks);
    RUN_TEST(test_UT_UART_03_error_flags);
    return UNITY_END();
}
