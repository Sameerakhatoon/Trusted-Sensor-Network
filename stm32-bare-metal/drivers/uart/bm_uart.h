/* SPDX-License-Identifier: Apache-2.0 */
/*
 * USART2 console and protocol transport with DMA in both directions
 * (section 6.9, RM0090 USART and DMA chapters).
 *
 * Reception: DMA1 stream 5 channel 4, circular, into a 512-byte buffer in
 * SRAM1. The USART IDLE interrupt, the DMA half and full interrupts and a
 * 1 ms poll all run the same function, which hands the bytes between the last
 * read position and the DMA write position (512 - NDTR) to the consumer. The
 * poll is the backstop for ES0182 2.11.1: an idle frame can be missed when
 * the remote transmitter's clock is faster than ours, with no workaround.
 *
 * If the DMA controller refuses circular mode (detected by read-back,
 * BM-DMA-03; Renode 1.17's STM32DMA model does this), the driver re-arms a
 * normal-mode transfer from the transfer-complete interrupt instead. The mode
 * in use is reported in the stats and listed in docs/emulator-vs-hardware.md.
 *
 * Transmission: DMA1 stream 6 channel 4 from a 1 KB software ring, one
 * contiguous chunk per transfer, continued from the TC interrupt.
 * bm_uart_write() never blocks.
 *
 * Parity is off. Note ES0182 2.11.2: in full duplex a DR write can clear PE.
 */
#ifndef BM_UART_H
#define BM_UART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_UART_RX_BUF_SIZE  512U
#define BM_UART_TX_RING_SIZE 1024U
#define BM_UART_DEFAULT_BAUD 115200U

typedef struct {
    uint32_t baud;
} bm_uart_cfg_t;

typedef struct {
    uint32_t rx_bytes;
    uint32_t tx_bytes;
    uint32_t overrun; /* ORE */
    uint32_t framing; /* FE */
    uint32_t noise;   /* NF */
    uint32_t parity;  /* PE */
    uint32_t rx_dropped;
    uint32_t tx_dropped;
    uint32_t idle_events;
    uint32_t dma_errors;
    uint8_t rx_circular; /* 1: circular DMA, 0: re-armed normal mode */
} bm_uart_stats_t;

typedef void (*bm_uart_rx_cb_t)(const uint8_t *data, size_t len, void *ctx);

/* Pure helper (UT-UART-01): BRR for 16x oversampling, rounded, and the
 * resulting error in parts per million. BM_ERR_BADARG above 2 percent. */
bm_err_t bm_uart_brr(uint32_t pclk_hz, uint32_t baud, uint32_t *brr, uint32_t *err_ppm);

bm_err_t bm_uart_init(const bm_uart_cfg_t *cfg, bm_uart_rx_cb_t rx_cb, void *ctx) BM_MUST_CHECK;
/* Queue bytes; returns how many were accepted. Never blocks. */
size_t bm_uart_write(const void *data, size_t len);
/* Wait until the TX ring is empty and the USART reports TC, bounded. */
bm_err_t bm_uart_flush(uint32_t timeout_ms);
/* Polled, interrupt-free output for the fault handler (BM-UART-07). Works
 * before bm_uart_init() too: it configures USART2 at 115200 if needed. */
void bm_uart_panic_write(const void *data, size_t len);
void bm_uart_get_stats(bm_uart_stats_t *out);
/* 1 ms backstop (BM-UART-03); register as a time hook. */
void bm_uart_poll(void);

/* Test hook: while held, no new TX chunk starts, so the ring fills as it
 * would behind a slow line. Used to force log overload (RN-LOG-01,
 * HIL-LOG-02); Renode's DMA otherwise drains the ring instantly. */
void bm_uart_tx_hold(bool hold);

/* Change the baud rate of a running USART2: waits for TC (bounded), then
 * UE off, BRR, UE on. BM_ERR_BADARG when the BRR error exceeds 2 percent
 * (bm_uart_brr). Bytes still queued for TX are sent at the new rate, so
 * flush first when the old rate matters (HIL-UART-01). */
bm_err_t bm_uart_set_baud(uint32_t baud) BM_MUST_CHECK;
/* Free bytes in the TX ring, for producers that pace themselves instead of
 * dropping (HIL-LOG-02). */
size_t bm_uart_tx_free(void);
/* Replace the RX consumer (for example a raw echo instead of the framed
 * protocol, HIL-UART-01) and return the previous one. Safe from the RX
 * callback itself. */
typedef struct {
    bm_uart_rx_cb_t cb;
    void *ctx;
} bm_uart_rx_consumer_t;
bm_uart_rx_consumer_t bm_uart_swap_rx(bm_uart_rx_consumer_t next);

/* RX delivery statistics (HIL-UART-02): how many receive passes delivered
 * bytes, by what started the pass, and the worst age of a byte at delivery.
 * The age is measured from the previous pass of the receive function, which
 * the 1 ms poll guarantees is at most a tick earlier, so it is an upper
 * bound on how long a byte waited in the DMA buffer. The half-transfer
 * interrupt only counts a buffer boundary and never delivers by itself
 * (bm_uart.c), so by_half stays 0 in circular mode. */
typedef struct {
    uint32_t by_idle;
    uint32_t by_half;
    uint32_t by_complete;
    uint32_t by_poll;
    uint32_t worst_age_us;
} bm_uart_rx_latency_t;
void bm_uart_get_rx_latency(bm_uart_rx_latency_t *out);
void bm_uart_reset_rx_latency(void);

/* Interrupt bodies, exported for host tests. */
void bm_uart_rx_process(void);
void bm_uart_usart_isr(void);

#endif /* BM_UART_H */
