/* SPDX-License-Identifier: Apache-2.0 */
/*
 * ISO 15765-2 (ISO-TP) over classic CAN, normal addressing, 11-bit IDs
 * (spec s6.12). Polled: the bxCAN FIFO ISR fills a ring, the main loop
 * feeds frames to isotp_on_frame() and calls isotp_tick() for timeouts and
 * paced consecutive frames.
 *
 * Frame types (first nibble of byte 0):
 *   0 Single Frame   [0L dd dd ...]       L = 1..7 data bytes
 *   1 First Frame    [1L LL dd x6]        12-bit length, 8..4095
 *   2 Consecutive    [2N dd x7]           N = sequence number, 1..15, 0, 1 ...
 *   3 Flow Control   [3S BS ST]           S: 0 continue, 1 wait, 2 overflow
 */
#ifndef TSN_ISOTP_H
#define TSN_ISOTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ISOTP_MAX_PDU 1100u

typedef struct {
    uint32_t id;
    uint8_t  dlc;
    uint8_t  data[8];
} can_frame_t;

typedef struct {
    int (*send)(void *ctx, const can_frame_t *f); /* 0 queued, else busy */
    void *ctx;
} can_if_t;

typedef struct {
    uint32_t (*now_ms)(void *ctx);
    void *ctx;
} clock_if_t;

typedef struct {
    uint32_t rx_id, tx_id, func_id;
    uint8_t  bs, stmin, pad;
    uint16_t n_bs_ms, n_cr_ms;
} isotp_cfg_t;

typedef enum { ISOTP_IDLE = 0, ISOTP_RX_CF, ISOTP_TX_WAIT_FC, ISOTP_TX_CF } isotp_state_t;

typedef struct {
    uint32_t rx_overflow;   /* FF longer than ISOTP_MAX_PDU (FS = 2 sent) */
    uint32_t rx_seq_error;
    uint32_t rx_timeout;    /* N_Cr */
    uint32_t tx_timeout;    /* N_Bs */
    uint32_t tx_aborted;    /* FC overflow from the peer */
    uint32_t ignored;       /* unexpected or malformed frames */
} isotp_stats_t;

typedef struct {
    isotp_cfg_t cfg;
    const can_if_t *can;
    const clock_if_t *clk;
    isotp_state_t state;
    /* reception */
    uint8_t  rx_buf[ISOTP_MAX_PDU];
    uint16_t rx_len, rx_got;
    uint8_t  rx_sn, rx_block;
    uint32_t rx_deadline;
    bool     rx_ready, rx_functional;
    /* transmission */
    uint8_t  tx_buf[ISOTP_MAX_PDU];
    uint16_t tx_len, tx_off;
    uint8_t  tx_sn, tx_bs, tx_block;
    uint32_t tx_stmin_ms;
    uint32_t tx_deadline, tx_last;
    isotp_stats_t stats;
} isotp_ctx_t;

void isotp_init(isotp_ctx_t *c, const isotp_cfg_t *cfg, const can_if_t *can, const clock_if_t *clk);
void isotp_on_frame(isotp_ctx_t *c, const can_frame_t *f);
/* Queue a message for sending. 0 ok, -1 too long, -2 a transmission is in progress. */
int  isotp_send(isotp_ctx_t *c, const uint8_t *data, size_t len);
/* Returns true once per complete received message. */
bool isotp_rx_ready(isotp_ctx_t *c, const uint8_t **data, size_t *len, bool *functional);
void isotp_tick(isotp_ctx_t *c);
bool isotp_tx_idle(const isotp_ctx_t *c);

#endif /* TSN_ISOTP_H */
