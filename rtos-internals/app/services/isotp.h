/*
 * isotp.h - ISO 15765-2 transport, normal 11-bit addressing (spec 6.18).
 *
 * Pure C: time comes in as a millisecond argument and frames leave through a
 * callback, so the host tests drive every path (T-HOST-11). In the firmware
 * the isotp_rx task owns one link (FW-ISOTP-06: the CAN ISR only queues).
 */
#ifndef ISOTP_H
#define ISOTP_H

#include <stdbool.h>
#include <stdint.h>

#ifndef ISOTP_BUF_SIZE
#define ISOTP_BUF_SIZE 4095u
#endif

typedef enum { ISOTP_IDLE = 0, ISOTP_RX_WAIT_CF, ISOTP_TX_WAIT_FC, ISOTP_TX_SENDING } isotp_state_t;

/* Results of isotp_on_frame and isotp_poll. */
typedef enum {
    ISOTP_EV_NONE = 0,
    ISOTP_EV_RX_DONE,      /* a whole message is in rx_buf[0 .. rx_len) */
    ISOTP_EV_RX_ABORT,     /* sequence error or N_Cr timeout: message dropped */
    ISOTP_EV_RX_OVERFLOW,  /* first frame too long: flow control Overflow sent */
    ISOTP_EV_TX_DONE,
    ISOTP_EV_TX_ABORT      /* N_Bs timeout or Overflow from the receiver */
} isotp_event_t;

typedef void (*isotp_send_fn)(void *ctx, uint16_t id, const uint8_t data[8]);

typedef struct {
    uint16_t tx_id;
    isotp_send_fn send;
    void *ctx;
    uint8_t cfg_bs;        /* block size we advertise (FW-ISOTP-02) */
    uint8_t cfg_stmin;     /* STmin we advertise, ms */
    uint16_t rx_cap;       /* receive buffer capacity (<= ISOTP_BUF_SIZE) */
    uint16_t n_cr_ms, n_bs_ms;

    isotp_state_t rx_state;
    uint16_t rx_len, rx_pos;
    uint8_t rx_sn, rx_bs_left;
    uint32_t rx_deadline;
    uint8_t rx_buf[ISOTP_BUF_SIZE];

    isotp_state_t tx_state;
    uint16_t tx_len, tx_pos;
    uint8_t tx_sn, tx_bs, tx_bs_left, tx_stmin;
    uint32_t tx_next, tx_deadline;
    uint8_t tx_buf[ISOTP_BUF_SIZE];

    uint32_t err_seq, err_timeout, err_overflow, frames_in, frames_out;
} isotp_link_t;

void isotp_init(isotp_link_t *l, uint16_t tx_id, isotp_send_fn send, void *ctx);
/* Feed a received frame (dlc bytes). */
isotp_event_t isotp_on_frame(isotp_link_t *l, const uint8_t *data, uint8_t dlc, uint32_t now);
/* Start sending a message; -1 if busy or too long. */
int isotp_send(isotp_link_t *l, const uint8_t *data, uint16_t len, uint32_t now);
/* Send due consecutive frames and expire timeouts. */
isotp_event_t isotp_poll(isotp_link_t *l, uint32_t now);
/* Milliseconds until the link next needs isotp_poll (UINT32_MAX if idle). */
uint32_t isotp_next_due(const isotp_link_t *l, uint32_t now);
bool isotp_tx_busy(const isotp_link_t *l);
bool isotp_rx_busy(const isotp_link_t *l);

/* STmin byte to milliseconds, rounded up (0xF1..0xF9 = 100..900 us). */
uint8_t isotp_stmin_ms(uint8_t stmin);

#endif
