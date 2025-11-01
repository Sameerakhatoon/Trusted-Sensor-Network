/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_uart.h"

#include <string.h>

#include "bm_clock.h"
#include "bm_cpu.h"
#include "bm_dma.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_ring.h"
#include "bm_sys.h"

#define RX_DMA_CTRL   1U
#define RX_DMA_STREAM 5U
#define TX_DMA_CTRL   1U
#define TX_DMA_STREAM 6U
#define DMA_CHANNEL   4U

_Static_assert((BM_UART_RX_BUF_SIZE & (BM_UART_RX_BUF_SIZE - 1U)) == 0U, "RX buffer must be a power of two");

/* DMA-able buffers: SRAM1 only (ADR-004, BM-MEM-03). */
static uint8_t s_rx_buf[BM_UART_RX_BUF_SIZE] __attribute__((section(".dma_bss"), aligned(4)));
static uint8_t s_tx_mem[BM_UART_TX_RING_SIZE] __attribute__((section(".dma_bss"), aligned(4)));

static bm_ring_t s_tx;
static volatile bool s_tx_busy;
static volatile bool s_tx_hold;
static uint32_t s_tx_chunk;

static bm_uart_rx_cb_t s_rx_cb;
static void *s_rx_ctx;
static uint32_t s_rx_last;            /* next byte to deliver */
static volatile uint32_t s_rx_events; /* DMA half and full boundary events */
static uint32_t s_rx_events_seen;
static bool s_rx_circular;
static bool s_inited;
static bm_uart_stats_t s_stats;

/* What started a receive pass (bm_uart_rx_latency_t). */
#define RX_SRC_IDLE     0U
#define RX_SRC_HALF     1U
#define RX_SRC_COMPLETE 2U
#define RX_SRC_POLL     3U
static bm_uart_rx_latency_t s_lat;
static uint32_t s_last_pass_cyc;

bm_err_t bm_uart_brr(uint32_t pclk_hz, uint32_t baud, uint32_t *brr, uint32_t *err_ppm)
{
    if ((baud == 0U) || (pclk_hz < (16U * baud))) {
        return BM_ERR_BADARG;
    }
    /* With 16x oversampling BRR holds USARTDIV x 16: the mantissa in bits
     * 15:4 and the fraction in 3:0 (RM0090 fractional baud rate). */
    const uint32_t div16 = (pclk_hz + (baud / 2U)) / baud;
    const uint64_t actual = (uint64_t)pclk_hz / div16;
    const uint64_t diff = (actual > baud) ? (actual - baud) : (baud - actual);
    const uint32_t ppm = (uint32_t)((diff * 1000000ULL) / baud);
    if ((div16 > 0xFFFFU) || (ppm > 20000U)) {
        return BM_ERR_BADARG;
    }
    if (brr != NULL) {
        *brr = div16;
    }
    if (err_ppm != NULL) {
        *err_ppm = ppm;
    }
    return BM_OK;
}

static void deliver(const uint8_t *p, uint32_t n)
{
    if (n == 0U) {
        return;
    }
    s_stats.rx_bytes += n;
    if (s_rx_cb != NULL) {
        s_rx_cb(p, n, s_rx_ctx);
    }
}

/* Boundaries that raise a DMA event: every half buffer in circular mode
 * (HT and TC), the buffer end only in the re-armed fallback (TC). */
static uint32_t boundaries_crossed(uint32_t from, uint32_t dist)
{
    const uint32_t step = s_rx_circular ? (BM_UART_RX_BUF_SIZE / 2U) : BM_UART_RX_BUF_SIZE;
    return ((from + dist) / step) - (from / step);
}

/* Called inside the receive pass's critical section: count the source of a
 * pass that delivered bytes and the time since the previous pass. */
static void note_pass(uint32_t src, bool delivered)
{
    const uint32_t now = bm_dwt_cycles();
    if (delivered) {
        if (src == RX_SRC_IDLE) {
            s_lat.by_idle++;
        } else if (src == RX_SRC_HALF) {
            s_lat.by_half++;
        } else if (src == RX_SRC_COMPLETE) {
            s_lat.by_complete++;
        } else {
            s_lat.by_poll++;
        }
        uint32_t per_us = g_bm_hclk_hz / 1000000UL;
        if (per_us == 0U) {
            per_us = 1U;
        }
        const uint32_t age_us = (now - s_last_pass_cyc) / per_us;
        if (age_us > s_lat.worst_age_us) {
            s_lat.worst_age_us = age_us;
        }
    }
    s_last_pass_cyc = now;
}

/* One function for IDLE, HT, TC and the 1 ms poll (BM-UART-02). It runs
 * with BASEPRI raised so the poll from SysTick cannot interleave with the
 * same call from a level 7 interrupt. */
static void rx_process(uint32_t src)
{
    const uint32_t prev = bm_crit_enter();
    const uint32_t bytes_before = s_stats.rx_bytes;
    uint32_t pos = BM_UART_RX_BUF_SIZE - bm_dma_remaining(RX_DMA_CTRL, RX_DMA_STREAM);
    if (pos > BM_UART_RX_BUF_SIZE) {
        pos = BM_UART_RX_BUF_SIZE;
    }
    const uint32_t last = s_rx_last;
    const uint32_t dist = (pos + BM_UART_RX_BUF_SIZE - last) % BM_UART_RX_BUF_SIZE;
    const uint32_t crossed = boundaries_crossed(last, (dist == 0U && pos != last) ? BM_UART_RX_BUF_SIZE : dist);
    const int32_t events = (int32_t)(s_rx_events - s_rx_events_seen);

    if (events >= (int32_t)crossed + 2) {
        /* The DMA lapped the reader: whole buffers were overwritten. */
        const uint32_t per_lap = s_rx_circular ? 2U : 1U;
        s_stats.rx_dropped += (((uint32_t)events - crossed) / per_lap) * BM_UART_RX_BUF_SIZE;
        s_rx_events_seen = s_rx_events;
        s_rx_last = pos % BM_UART_RX_BUF_SIZE;
        note_pass(src, false);
        bm_crit_exit(prev);
        return;
    }
    if (pos > last) {
        deliver(&s_rx_buf[last], pos - last);
    } else if ((pos < last) || ((events > 0) && (crossed > 0U))) {
        deliver(&s_rx_buf[last], BM_UART_RX_BUF_SIZE - last);
        deliver(&s_rx_buf[0], pos);
    } else {
        /* nothing new */
    }
    if (events >= (int32_t)crossed) {
        s_rx_events_seen = s_rx_events;
    } else {
        s_rx_events_seen += crossed; /* events for these boundaries come later */
    }
    s_rx_last = pos % BM_UART_RX_BUF_SIZE;
    note_pass(src, s_stats.rx_bytes != bytes_before);
    bm_crit_exit(prev);
}

void bm_uart_rx_process(void)
{
    rx_process(RX_SRC_POLL);
}

static void rx_dma_cb(bm_dma_event_t ev, void *ctx)
{
    (void)ctx;
    if (ev == BM_DMA_EV_ERROR) {
        s_stats.dma_errors++;
        return;
    }
    s_rx_events++;
    /* Half transfer only counts the boundary; delivery happens on transfer
     * complete, IDLE or the 1 ms poll. When interrupts were masked long
     * enough for both HT and TC to be pending, both are counted before the
     * single process call, so a lapped reader is detected. */
    if (ev == BM_DMA_EV_HALF) {
        return;
    }
    rx_process(RX_SRC_COMPLETE);
    if ((ev == BM_DMA_EV_DONE) && !s_rx_circular) {
        bm_ignore(bm_dma_rearm(RX_DMA_CTRL, RX_DMA_STREAM, s_rx_buf, BM_UART_RX_BUF_SIZE));
    }
}

static void tx_start_chunk(void)
{
    const uint8_t *p = NULL;
    if (s_tx_hold) {
        s_tx_busy = false;
        return;
    }
    const uint32_t n = bm_ring_peek_contig(&s_tx, &p);
    if (n == 0U) {
        s_tx_busy = false;
        return;
    }
    s_tx_chunk = (n > 0xFFFFU) ? 0xFFFFU : n;
    s_tx_busy = true;
    if (bm_dma_rearm(TX_DMA_CTRL, TX_DMA_STREAM, (void *)(uintptr_t)p, (uint16_t)s_tx_chunk) != BM_OK) {
        s_stats.dma_errors++;
        s_tx_busy = false;
    }
}

static void tx_dma_cb(bm_dma_event_t ev, void *ctx)
{
    (void)ctx;
    if (ev == BM_DMA_EV_ERROR) {
        s_stats.dma_errors++;
    }
    if (ev == BM_DMA_EV_HALF) {
        return;
    }
    bm_ring_consume(&s_tx, s_tx_chunk);
    s_stats.tx_bytes += s_tx_chunk;
    s_tx_chunk = 0U;
    tx_start_chunk();
}

static bm_err_t start_rx_dma(void)
{
    bm_dma_cfg_t c = {.ctrl = RX_DMA_CTRL,
                      .stream = RX_DMA_STREAM,
                      .channel = DMA_CHANNEL,
                      .dir = BM_DMA_P2M,
                      .circular = true,
                      .minc = true,
                      .pinc = false,
                      .psize = 1U,
                      .msize = 1U,
                      .priority = 2U,
                      .half_irq = true};
    bm_err_t err = bm_dma_config(&c, &BM_USART2->DR, s_rx_buf, BM_UART_RX_BUF_SIZE, rx_dma_cb, NULL);
    s_rx_circular = (err == BM_OK);
    if (err == BM_ERR_HW) {
        /* Circular mode not available: re-armed normal mode (header note). */
        c.circular = false;
        c.half_irq = false;
        err = bm_dma_config(&c, &BM_USART2->DR, s_rx_buf, BM_UART_RX_BUF_SIZE, rx_dma_cb, NULL);
    }
    if (err != BM_OK) {
        return err;
    }
    s_stats.rx_circular = s_rx_circular ? 1U : 0U;
    return bm_dma_start(RX_DMA_CTRL, RX_DMA_STREAM);
}

bm_err_t bm_uart_init(const bm_uart_cfg_t *cfg, bm_uart_rx_cb_t rx_cb, void *ctx)
{
    const uint32_t baud = (cfg != NULL) ? cfg->baud : BM_UART_DEFAULT_BAUD;
    uint32_t brr = 0U;
    bm_err_t err = bm_uart_brr(bm_clock_hz(BM_CLK_PCLK1), baud, &brr, NULL);
    if (err != BM_OK) {
        return err;
    }
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_USART2EN);
    bm_usart_regs_t *u = BM_USART2;
    BM_WR(u->CR1, 0U);
    BM_WR(u->CR2, 0U); /* 1 stop bit */
    BM_WR(u->CR3, 0U);
    BM_WR(u->BRR, brr);

    (void)bm_ring_init(&s_tx, s_tx_mem, BM_UART_TX_RING_SIZE);
    s_tx_busy = false;
    s_rx_cb = rx_cb;
    s_rx_ctx = ctx;
    s_rx_last = 0U;
    s_rx_events = 0U;
    s_rx_events_seen = 0U;
    (void)memset(&s_stats, 0, sizeof s_stats);
    (void)memset(&s_lat, 0, sizeof s_lat);
    s_last_pass_cyc = bm_dwt_cycles();

    err = start_rx_dma();
    if (err != BM_OK) {
        return err;
    }
    const bm_dma_cfg_t t = {.ctrl = TX_DMA_CTRL,
                            .stream = TX_DMA_STREAM,
                            .channel = DMA_CHANNEL,
                            .dir = BM_DMA_M2P,
                            .circular = false,
                            .minc = true,
                            .pinc = false,
                            .psize = 1U,
                            .msize = 1U,
                            .priority = 1U,
                            .half_irq = false};
    err = bm_dma_config(&t, &BM_USART2->DR, s_tx_mem, 1U, tx_dma_cb, NULL);
    if (err != BM_OK) {
        return err;
    }

    /* 8N1, receiver and transmitter, IDLE interrupt, DMA both ways, error
     * interrupt for framing and noise in DMA mode (EIE). */
    BM_WR(u->CR3, BM_USART_CR3_DMAR | BM_USART_CR3_DMAT | BM_USART_CR3_EIE);
    BM_WR(u->CR1, BM_USART_CR1_UE | BM_USART_CR1_TE | BM_USART_CR1_RE | BM_USART_CR1_IDLEIE);

    err = bm_nvic_enable(BM_IRQ_USART2, BM_PRIO_UART_RX);
    if (err == BM_OK) {
        err = bm_dma_irq_enable(RX_DMA_CTRL, RX_DMA_STREAM, BM_PRIO_UART_RX);
    }
    if (err == BM_OK) {
        err = bm_dma_irq_enable(TX_DMA_CTRL, TX_DMA_STREAM, BM_PRIO_UART_TX);
    }
    s_inited = (err == BM_OK);
    return err;
}

size_t bm_uart_write(const void *data, size_t len)
{
    if (!s_inited || (data == NULL)) {
        return 0U;
    }
    /* Several producers (main loop, logging from interrupts): the ring put
     * and the DMA kick run in one critical section. */
    const uint32_t prev = bm_crit_enter();
    const uint32_t n = bm_ring_put(&s_tx, data, (uint32_t)len);
    s_stats.tx_dropped += (uint32_t)len - n;
    if (!s_tx_busy) {
        tx_start_chunk();
    }
    bm_crit_exit(prev);
    return n;
}

bm_err_t bm_uart_flush(uint32_t timeout_ms)
{
    const uint32_t steps = timeout_ms * 100U;
    for (uint32_t i = 0U; i <= steps; i++) {
        if (!s_tx_busy && (bm_ring_count(&s_tx) == 0U) && ((BM_RD(BM_USART2->SR) & BM_USART_SR_TC) != 0U)) {
            return BM_OK;
        }
        bm_delay_us(10U);
    }
    return BM_ERR_TIMEOUT;
}

void bm_uart_panic_write(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    bm_usart_regs_t *u = BM_USART2;
    if ((BM_RD(BM_RCC->APB1ENR) & BM_RCC_APB1ENR_USART2EN) == 0U) {
        uint32_t brr = 0U;
        bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_USART2EN);
        bm_ignore(bm_uart_brr(bm_clock_hz(BM_CLK_PCLK1), BM_UART_DEFAULT_BAUD, &brr, NULL));
        BM_WR(u->BRR, brr);
    }
    BM_CLR(u->CR3, BM_USART_CR3_DMAT);
    BM_SET(u->CR1, BM_USART_CR1_UE | BM_USART_CR1_TE);
    for (size_t i = 0U; i < len; i++) {
        bm_ignore(bm_wait_reg(&u->SR, BM_USART_SR_TXE, BM_USART_SR_TXE, 1000U));
        BM_WR(u->DR, p[i]);
    }
    bm_ignore(bm_wait_reg(&u->SR, BM_USART_SR_TC, BM_USART_SR_TC, 1000U));
}

void bm_uart_tx_hold(bool hold)
{
    const uint32_t prev = bm_crit_enter();
    s_tx_hold = hold;
    if (!hold && !s_tx_busy) {
        tx_start_chunk();
    }
    bm_crit_exit(prev);
}

void bm_uart_get_stats(bm_uart_stats_t *out)
{
    if (out != NULL) {
        const uint32_t prev = bm_crit_enter();
        *out = s_stats;
        bm_crit_exit(prev);
    }
}

void bm_uart_poll(void)
{
    if (s_inited) {
        rx_process(RX_SRC_POLL);
    }
}

bm_err_t bm_uart_set_baud(uint32_t baud)
{
    uint32_t brr = 0U;
    const bm_err_t err = bm_uart_brr(bm_clock_hz(BM_CLK_PCLK1), baud, &brr, NULL);
    if (err != BM_OK) {
        return err;
    }
    if (!s_inited) {
        return BM_ERR_STATE;
    }
    bm_usart_regs_t *u = BM_USART2;
    /* The last character must leave the shift register at the old rate:
     * one character at 9600 baud is about 1 ms. */
    const bm_err_t werr = bm_wait_reg(&u->SR, BM_USART_SR_TC, BM_USART_SR_TC, 2000U);
    BM_CLR(u->CR1, BM_USART_CR1_UE);
    BM_WR(u->BRR, brr);
    BM_SET(u->CR1, BM_USART_CR1_UE);
    return werr;
}

size_t bm_uart_tx_free(void)
{
    if (!s_inited) {
        return 0U;
    }
    return bm_ring_space(&s_tx);
}

bm_uart_rx_consumer_t bm_uart_swap_rx(bm_uart_rx_consumer_t next)
{
    const uint32_t prev = bm_crit_enter();
    const bm_uart_rx_consumer_t old = {s_rx_cb, s_rx_ctx};
    s_rx_cb = next.cb;
    s_rx_ctx = next.ctx;
    bm_crit_exit(prev);
    return old;
}

void bm_uart_get_rx_latency(bm_uart_rx_latency_t *out)
{
    if (out != NULL) {
        const uint32_t prev = bm_crit_enter();
        *out = s_lat;
        bm_crit_exit(prev);
    }
}

void bm_uart_reset_rx_latency(void)
{
    const uint32_t prev = bm_crit_enter();
    (void)memset(&s_lat, 0, sizeof s_lat);
    bm_crit_exit(prev);
}

void bm_uart_usart_isr(void)
{
    bm_usart_regs_t *u = BM_USART2;
    const uint32_t sr = BM_RD(u->SR);
    const uint32_t clear_by_dr = BM_USART_SR_IDLE | BM_USART_SR_ORE | BM_USART_SR_FE | BM_USART_SR_NF | BM_USART_SR_PE;
    if ((sr & BM_USART_SR_ORE) != 0U) {
        s_stats.overrun++;
    }
    if ((sr & BM_USART_SR_FE) != 0U) {
        s_stats.framing++;
    }
    if ((sr & BM_USART_SR_NF) != 0U) {
        s_stats.noise++;
    }
    if ((sr & BM_USART_SR_PE) != 0U) {
        s_stats.parity++;
    }
    if ((sr & BM_USART_SR_IDLE) != 0U) {
        s_stats.idle_events++;
    }
    if ((sr & clear_by_dr) != 0U) {
        /* SR read then DR read clears IDLE and the error flags (RM0090
         * USART status register). With DMA reception RXNE is already clear,
         * so this read does not take a byte from the DMA. */
        (void)BM_RD(u->DR);
    }
    rx_process(RX_SRC_IDLE);
    bm_dsb();
}

void USART2_IRQHandler(void);
void USART2_IRQHandler(void)
{
    bm_uart_usart_isr();
}
