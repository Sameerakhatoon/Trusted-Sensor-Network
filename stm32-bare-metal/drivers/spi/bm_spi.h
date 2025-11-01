/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SPI1 master (section 6.11, RM0090 SPI chapter).
 *
 * 8-bit frames, MSB first, software slave management (SSM = 1 and SSI = 1:
 * without SSI the peripheral sees itself selected as a slave and raises
 * MODF). Chip select is a GPIO driven around each transaction. Transfers of
 * up to 8 bytes are polled; longer ones use DMA2 stream 2 (RX) and stream 3
 * (TX), channel 3, and complete through a callback.
 *
 * End of transfer follows RM0090 "disabling the SPI": wait RXNE for the last
 * byte, then TXE = 1, then BSY = 0, all bounded, before CS is released
 * (BM-SPI-04, also ES0182 2.12.1). This driver uses neither the CRC nor slave
 * mode, so ES0182 2.12.3 to 2.12.5 do not apply.
 *
 * SCK = APB2 (84 MHz) / br_div. /16 gives 5.25 MHz, inside the 10 MHz limit
 * of both accelerometers; BM_SPI_SLOW selects /64 (1.3 MHz) so a 24 MS/s
 * logic analyzer gets enough samples per bit.
 */
#ifndef BM_SPI_H
#define BM_SPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"
#include "bm_pins.h"

#define BM_SPI_POLL_MAX 8U
/* Largest transfer: the accelerometer's FIFO burst of 31 samples is 187
 * bytes (BM-ACC-07). The DMA bounce buffers are this size each. */
#define BM_SPI_DMA_MAX 192U

typedef struct {
    bm_port_t cs_port;
    uint8_t cs_pin;
    uint8_t cpol, cpha; /* LIS3DSH and LIS302DL: mode 3 */
    uint16_t br_div;    /* 2, 4, 8, ... 256 */
    uint8_t cs_setup_us;
    uint8_t cs_hold_us;
} bm_spi_dev_t;

typedef void (*bm_spi_cb_t)(bm_err_t status, void *ctx);

typedef struct {
    uint32_t transfers;
    uint32_t dma_transfers;
    uint32_t overruns;
    uint32_t mode_faults;
    uint32_t timeouts;
    uint32_t busy_rejects;
} bm_spi_stats_t;

/* Pure: BR field for a divisor (2 -> 0 ... 256 -> 7), or -1 if invalid. */
int bm_spi_br_field(uint16_t div);
/* Pure (UT-SPI-01): true when a transfer of len bytes goes through DMA. */
static inline bool bm_spi_uses_dma(size_t len)
{
    return len > BM_SPI_POLL_MAX;
}

bm_err_t bm_spi_init(void) BM_MUST_CHECK;
/* Full duplex. tx may be NULL (sends 0x00), rx may be NULL. cb NULL means
 * blocking; with a callback, a DMA transfer returns at once and calls back
 * from the DMA interrupt. A second caller gets BM_ERR_BUSY (BM-SPI-06). */
bm_err_t bm_spi_xfer(const bm_spi_dev_t *dev, const uint8_t *tx, uint8_t *rx, size_t len, bm_spi_cb_t cb,
                     void *ctx) BM_MUST_CHECK;
/* As bm_spi_xfer, with force_dma = true to use the DMA path for any length
 * (the accelerometer's 7-byte data-ready burst, BM-ACC-04). */
bm_err_t bm_spi_xfer_ex(const bm_spi_dev_t *dev, const uint8_t *tx, uint8_t *rx, size_t len, bm_spi_cb_t cb, void *ctx,
                        bool force_dma) BM_MUST_CHECK;
bool bm_spi_busy(void);
void bm_spi_get_stats(bm_spi_stats_t *out);

#endif /* BM_SPI_H */
