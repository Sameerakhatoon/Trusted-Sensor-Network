/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UART link framing (spec s6.11): each frame is
 *   COBS(type || data || CRC32_LE(type || data)) followed by 0x00.
 * Type 0x01 carries a UDS PDU either way, 0x02 a log line, 0x03 the
 * recovery banner. Frames that decode to more than 1,040 bytes, have bad
 * COBS or a bad CRC are dropped and counted, and the receiver resyncs at
 * the next 0x00 (SB-UART-03). No ACK layer: a lost frame is a missing UDS
 * response, retried by the tester as on CAN (ADR-09).
 */
#ifndef TSN_UART_LINK_H
#define TSN_UART_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cobs.h"

#define LINK_TYPE_UDS    0x01u
#define LINK_TYPE_LOG    0x02u
#define LINK_TYPE_BANNER 0x03u
#define LINK_MAX_FRAME   1040u   /* decoded: type + data + CRC */
#define LINK_MAX_ENC     (COBS_MAX_ENCODED(LINK_MAX_FRAME) + 1u)

typedef void (*link_rx_cb_t)(uint8_t type, const uint8_t *data, size_t len, void *ctx);
typedef void (*link_tx_fn_t)(const uint8_t *d, size_t n, void *ctx);

typedef struct {
    uint8_t enc[LINK_MAX_ENC];
    uint8_t dec[LINK_MAX_FRAME];
    size_t n;
    bool overflow;
    uint32_t frames, discards;
    link_rx_cb_t rx;
    link_tx_fn_t tx;
    void *ctx;
} uart_link_t;

void uart_link_init(uart_link_t *l, link_rx_cb_t rx, link_tx_fn_t tx, void *ctx);
void uart_link_feed(uart_link_t *l, const uint8_t *d, size_t n);
int  uart_link_send(uart_link_t *l, uint8_t type, const uint8_t *data, size_t len);

#endif /* TSN_UART_LINK_H */
