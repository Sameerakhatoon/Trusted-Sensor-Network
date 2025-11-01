/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_spi.h"

#include <string.h>

#include "bm_cpu.h"
#include "bm_dma.h"
#include "bm_gpio.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"

#define RX_CTRL         2U
#define RX_STREAM       2U
#define TX_CTRL         2U
#define TX_STREAM       3U
#define DMA_CH          3U
#define FLAG_TIMEOUT_US 200U

static volatile bool s_busy;
static const bm_spi_dev_t *s_dev;
static bm_spi_cb_t s_cb;
static void *s_ctx;
static uint8_t *s_rx_user;
static size_t s_len;
static bm_spi_stats_t s_stats;
/* DMA bounce buffers: callers' buffers may live on the CCM stack, which DMA
 * cannot reach (ADR-004). */
static uint8_t s_dma_tx[BM_SPI_DMA_MAX] __attribute__((section(".dma_bss"), aligned(4)));
static uint8_t s_dma_rx[BM_SPI_DMA_MAX] __attribute__((section(".dma_bss"), aligned(4)));

int bm_spi_br_field(uint16_t div)
{
    int f = 0;
    for (uint16_t d = 2U; d <= 256U; d = (uint16_t)(d * 2U)) {
        if (d == div) {
            return f;
        }
        f++;
    }
    return -1;
}

bm_err_t bm_spi_init(void)
{
    bm_rcc_enable(&BM_RCC->APB2ENR, BM_RCC_APB2ENR_SPI1EN);
    BM_WR(BM_SPI1->CR1, 0U);
    BM_WR(BM_SPI1->CR2, 0U);
    s_busy = false;
    (void)memset(&s_stats, 0, sizeof s_stats);
    bm_err_t err = bm_dma_irq_enable(RX_CTRL, RX_STREAM, BM_PRIO_SENSOR);
    if (err == BM_OK) {
        err = bm_dma_irq_enable(TX_CTRL, TX_STREAM, BM_PRIO_SENSOR);
    }
    return err;
}

static bool claim(void)
{
    const uint32_t prev = bm_crit_enter_all();
    const bool ok = !s_busy;
    if (ok) {
        s_busy = true;
    }
    bm_crit_exit_all(prev);
    return ok;
}

static bm_err_t configure(const bm_spi_dev_t *dev)
{
    uint16_t div = dev->br_div;
#if BM_SPI_SLOW
    div = 64U; /* analyzer-friendly clock (section 6.11) */
#endif
    const int br = bm_spi_br_field(div);
    if (br < 0) {
        return BM_ERR_BADARG;
    }
    uint32_t cr1 = BM_SPI_CR1_MSTR | BM_SPI_CR1_SSM | BM_SPI_CR1_SSI | BM_FIELD((uint32_t)br, BM_SPI_CR1_BR_Pos);
    if (dev->cpol != 0U) {
        cr1 |= BM_SPI_CR1_CPOL;
    }
    if (dev->cpha != 0U) {
        cr1 |= BM_SPI_CR1_CPHA;
    }
    BM_WR(BM_SPI1->CR1, cr1);
    BM_SET(BM_SPI1->CR1, BM_SPI_CR1_SPE);
    return BM_OK;
}

static void cs_assert(const bm_spi_dev_t *dev)
{
    bm_gpio_clear(dev->cs_port, dev->cs_pin);
    if (dev->cs_setup_us != 0U) {
        bm_delay_us(dev->cs_setup_us);
    }
}

/* RM0090 disabling procedure: last RXNE, TXE = 1, BSY = 0, then CS and
 * SPE (BM-SPI-04). OVR is cleared by reading DR then SR (BM-SPI-05). */
static bm_err_t finish(const bm_spi_dev_t *dev, bm_err_t status)
{
    if (bm_wait_reg(&BM_SPI1->SR, BM_SPI_SR_TXE, BM_SPI_SR_TXE, FLAG_TIMEOUT_US) != BM_OK) {
        status = (status == BM_OK) ? BM_ERR_TIMEOUT : status;
    }
    if (bm_wait_reg(&BM_SPI1->SR, BM_SPI_SR_BSY, 0U, FLAG_TIMEOUT_US) != BM_OK) {
        status = (status == BM_OK) ? BM_ERR_TIMEOUT : status;
    }
    const uint32_t sr = BM_RD(BM_SPI1->SR);
    if ((sr & BM_SPI_SR_OVR) != 0U) {
        (void)BM_RD(BM_SPI1->DR);
        (void)BM_RD(BM_SPI1->SR);
        s_stats.overruns++;
        status = (status == BM_OK) ? BM_ERR_OVR : status;
    }
    if ((sr & BM_SPI_SR_MODF) != 0U) {
        /* MODF is cleared by reading SR then writing CR1. */
        BM_WR(BM_SPI1->CR1, BM_RD(BM_SPI1->CR1));
        s_stats.mode_faults++;
        status = (status == BM_OK) ? BM_ERR_HW : status;
    }
    if (status == BM_ERR_TIMEOUT) {
        s_stats.timeouts++;
    }
    if (dev->cs_hold_us != 0U) {
        bm_delay_us(dev->cs_hold_us);
    }
    bm_gpio_set(dev->cs_port, dev->cs_pin);
    BM_CLR(BM_SPI1->CR1, BM_SPI_CR1_SPE);
    BM_CLR(BM_SPI1->CR2, BM_SPI_CR2_RXDMAEN | BM_SPI_CR2_TXDMAEN);
    return status;
}

static bm_err_t xfer_polled(const uint8_t *tx, uint8_t *rx, size_t len)
{
    for (size_t i = 0U; i < len; i++) {
        if (bm_wait_reg(&BM_SPI1->SR, BM_SPI_SR_TXE, BM_SPI_SR_TXE, FLAG_TIMEOUT_US) != BM_OK) {
            return BM_ERR_TIMEOUT;
        }
        BM_WR(BM_SPI1->DR, (tx != NULL) ? tx[i] : 0U);
        /* Read DR for every byte written, so OVR cannot build up. */
        if (bm_wait_reg(&BM_SPI1->SR, BM_SPI_SR_RXNE, BM_SPI_SR_RXNE, FLAG_TIMEOUT_US) != BM_OK) {
            return BM_ERR_TIMEOUT;
        }
        const uint8_t b = (uint8_t)BM_RD(BM_SPI1->DR);
        if (rx != NULL) {
            rx[i] = b;
        }
    }
    return BM_OK;
}

static void dma_done(bm_err_t st)
{
    const bm_spi_dev_t *dev = s_dev;
    bm_ignore(bm_dma_stop(TX_CTRL, TX_STREAM));
    bm_ignore(bm_dma_stop(RX_CTRL, RX_STREAM));
    st = finish(dev, st);
    if ((s_rx_user != NULL) && (st == BM_OK)) {
        (void)memcpy(s_rx_user, s_dma_rx, s_len);
    }
    bm_spi_cb_t cb = s_cb;
    void *ctx = s_ctx;
    s_busy = false;
    if (cb != NULL) {
        cb(st, ctx);
    }
}

static void rx_dma_cb(bm_dma_event_t ev, void *ctx)
{
    (void)ctx;
    if (ev == BM_DMA_EV_DONE) {
        dma_done(BM_OK);
    } else if (ev == BM_DMA_EV_ERROR) {
        dma_done(BM_ERR_HW);
    } else {
        /* half transfer not used */
    }
}

static bm_err_t start_dma(const uint8_t *tx, size_t len)
{
    const bm_dma_cfg_t rxc = {.ctrl = RX_CTRL,
                              .stream = RX_STREAM,
                              .channel = DMA_CH,
                              .dir = BM_DMA_P2M,
                              .minc = true,
                              .psize = 1U,
                              .msize = 1U,
                              .priority = 2U};
    const bm_dma_cfg_t txc = {.ctrl = TX_CTRL,
                              .stream = TX_STREAM,
                              .channel = DMA_CH,
                              .dir = BM_DMA_M2P,
                              .minc = true,
                              .psize = 1U,
                              .msize = 1U,
                              .priority = 2U};
    if (tx != NULL) {
        (void)memcpy(s_dma_tx, tx, len);
    } else {
        (void)memset(s_dma_tx, 0, len);
    }
    bm_err_t err = bm_dma_config(&rxc, &BM_SPI1->DR, s_dma_rx, (uint16_t)len, rx_dma_cb, NULL);
    if (err == BM_OK) {
        err = bm_dma_config(&txc, &BM_SPI1->DR, s_dma_tx, (uint16_t)len, NULL, NULL);
    }
    if (err == BM_OK) {
        /* RX stream first, so no received byte is missed (AN4031). */
        BM_SET(BM_SPI1->CR2, BM_SPI_CR2_RXDMAEN);
        err = bm_dma_start(RX_CTRL, RX_STREAM);
    }
    if (err == BM_OK) {
        err = bm_dma_start(TX_CTRL, TX_STREAM);
        BM_SET(BM_SPI1->CR2, BM_SPI_CR2_TXDMAEN);
    }
    return err;
}

static volatile bool s_blocking_done;
static volatile bm_err_t s_blocking_status;

static void blocking_cb(bm_err_t st, void *ctx)
{
    (void)ctx;
    s_blocking_status = st;
    s_blocking_done = true;
}

bm_err_t bm_spi_xfer(const bm_spi_dev_t *dev, const uint8_t *tx, uint8_t *rx, size_t len, bm_spi_cb_t cb, void *ctx)
{
    return bm_spi_xfer_ex(dev, tx, rx, len, cb, ctx, false);
}

bm_err_t bm_spi_xfer_ex(const bm_spi_dev_t *dev, const uint8_t *tx, uint8_t *rx, size_t len, bm_spi_cb_t cb, void *ctx,
                        bool force_dma)
{
    if ((dev == NULL) || (len == 0U) || (len > BM_SPI_DMA_MAX)) {
        return BM_ERR_BADARG;
    }
    if (!claim()) {
        s_stats.busy_rejects++;
        return BM_ERR_BUSY;
    }
    bm_err_t err = configure(dev);
    if (err != BM_OK) {
        s_busy = false;
        return err;
    }
    s_stats.transfers++;
    cs_assert(dev);
    if (!force_dma && !bm_spi_uses_dma(len)) {
        err = xfer_polled(tx, rx, len);
        err = finish(dev, err);
        s_busy = false;
        if (cb != NULL) {
            cb(err, ctx);
        }
        return err;
    }
    s_stats.dma_transfers++;
    s_dev = dev;
    s_rx_user = rx;
    s_len = len;
    const bool blocking = (cb == NULL);
    s_blocking_done = false;
    s_cb = blocking ? blocking_cb : cb;
    s_ctx = ctx;
    err = start_dma(tx, len);
    if (err != BM_OK) {
        err = finish(dev, err);
        s_busy = false;
        return err;
    }
    if (!blocking) {
        return BM_OK;
    }
    /* A 192-byte burst at 5.25 MHz takes about 300 us; allow 5 ms. */
    for (uint32_t i = 0U; (i < 5000U) && !s_blocking_done; i++) {
        bm_delay_us(1U);
    }
    if (!s_blocking_done) {
        dma_done(BM_ERR_TIMEOUT);
        return BM_ERR_TIMEOUT;
    }
    return s_blocking_status;
}

bool bm_spi_busy(void)
{
    return s_busy;
}

void bm_spi_get_stats(bm_spi_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}
