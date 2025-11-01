/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Binding of the accelerometer service to the Discovery board: SPI1, chip
 * select on PE3, data ready on PE0 (EXTI0), motion wake on PE1 (EXTI1).
 */
#include <stddef.h>

#include "bm_acc.h"
#include "bm_exti.h"
#include "bm_gpio.h"
#include "bm_spi.h"
#include "irq_prio.h"
#include "mb997.h"

static const bm_spi_dev_t s_acc_dev = {
    .cs_port = BM_PORT_E,
    .cs_pin = 3U,
    .cpol = 1U,
    .cpha = 1U,
    .br_div = 16U, /* 84 MHz / 16 = 5.25 MHz, under the 10 MHz limit */
    .cs_setup_us = 0U,
    .cs_hold_us = 0U,
};

static bm_err_t bus_xfer(const uint8_t *tx, uint8_t *rx, size_t len)
{
    return bm_spi_xfer(&s_acc_dev, tx, rx, len, NULL, NULL);
}

static void (*s_done)(bm_err_t, void *);
static void *s_done_ctx;

static void spi_done(bm_err_t st, void *ctx)
{
    (void)ctx;
    if (s_done != NULL) {
        s_done(st, s_done_ctx);
    }
}

/* The FIFO watermark burst goes through the SPI driver's DMA buffers in one
 * transfer (BM-ACC-07). */
_Static_assert(BM_ACC_FIFO_BURST_MAX <= BM_SPI_DMA_MAX, "a 31-sample FIFO burst fits one SPI DMA transfer");

static bm_err_t bus_xfer_async(const uint8_t *tx, uint8_t *rx, size_t len, void (*done)(bm_err_t, void *), void *ctx)
{
    s_done = done;
    s_done_ctx = ctx;
    /* DMA burst with no CPU polling (BM-ACC-04, BM-ACC-07). */
    return bm_spi_xfer_ex(&s_acc_dev, tx, rx, len, spi_done, NULL, true);
}

/* Another FIFO drain step from a fresh EXTI 0 interrupt (BM-ACC-07). */
static void bus_rerun(void)
{
    bm_exti_pend_soft(0U);
}

static const bm_acc_bus_t s_bus = {bus_xfer, bus_xfer_async, bus_rerun};

static void drdy_isr(uint8_t line, void *ctx)
{
    (void)line;
    (void)ctx;
    bm_acc_on_drdy();
}

bm_err_t bm_acc_board_init(void)
{
    static const bm_pin_id_t pins[] = {BM_PIN_SPI1_SCK, BM_PIN_SPI1_MISO, BM_PIN_SPI1_MOSI,
                                       BM_PIN_ACC_CS,   BM_PIN_ACC_INT1,  BM_PIN_ACC_INT2};
    for (size_t i = 0U; i < (sizeof pins / sizeof pins[0]); i++) {
        const bm_err_t err = bm_gpio_config(bm_board_pin(pins[i]));
        if (err != BM_OK) {
            return err;
        }
    }
    bm_err_t err = bm_spi_init();
    if (err != BM_OK) {
        return err;
    }
    bm_acc_set_bus(&s_bus);
    /* EXTI0 belongs to the accelerometer (section 4.3). */
    err = bm_exti_config(0U, BM_PORT_E, BM_EXTI_RISING, drdy_isr, NULL);
    if (err == BM_OK) {
        err = bm_exti_irq_enable(0U, BM_PRIO_SENSOR);
    }
    return err;
}
