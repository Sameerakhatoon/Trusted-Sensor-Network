/*
 * isotp.c - ISO 15765-2 (ISO-TP) normal addressing, summarised from the
 * standard's frame definitions and the Linux can-isotp documentation:
 *
 *   PCI high nibble 0 single frame    0L                 L = 1..7
 *                   1 first frame     1H LL              12-bit length
 *                   2 consecutive     2N                 N = sequence 0..15
 *                   3 flow control    3S BS STmin        S: 0 CTS, 1 WAIT, 2 OVFLW
 *
 * Frames are always 8 bytes, padded with 0xCC (the shared contract).
 */
#include "isotp.h"

#include <string.h>

#include "can_ids.h"

#define PAD ISOTP_PADDING

static bool after(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

uint8_t isotp_stmin_ms(uint8_t s)
{
    if (s <= 0x7Fu) {
        return s;
    }
    if (s >= 0xF1u && s <= 0xF9u) {
        return 1u; /* 100 to 900 us: our timer has 1 ms resolution */
    }
    return 0x7Fu; /* reserved values: use the longest (ISO 15765-2) */
}

void isotp_init(isotp_link_t *l, uint16_t tx_id, isotp_send_fn send, void *ctx)
{
    memset(l, 0, sizeof *l);
    l->tx_id = tx_id;
    l->send = send;
    l->ctx = ctx;
    l->cfg_bs = ISOTP_BS;
    l->cfg_stmin = ISOTP_STMIN_MS;
    l->rx_cap = ISOTP_BUF_SIZE;
    l->n_cr_ms = ISOTP_N_CR_MS;
    l->n_bs_ms = ISOTP_N_BS_MS;
}

static void out(isotp_link_t *l, uint8_t *f)
{
    l->frames_out++;
    l->send(l->ctx, l->tx_id, f);
}

static void send_fc(isotp_link_t *l, uint8_t status)
{
    uint8_t f[8];
    memset(f, PAD, sizeof f);
    f[0] = (uint8_t)(0x30u | status);
    f[1] = l->cfg_bs;
    f[2] = l->cfg_stmin;
    out(l, f);
}

static isotp_event_t rx_frame(isotp_link_t *l, const uint8_t *d, uint8_t dlc, uint32_t now)
{
    uint8_t type = d[0] >> 4;
    if (type == 0u) { /* single frame: also aborts a reception in progress */
        uint8_t len = d[0] & 0x0Fu;
        if (len == 0u || len > 7u || len + 1u > dlc) {
            return ISOTP_EV_NONE;
        }
        memcpy(l->rx_buf, &d[1], len);
        l->rx_len = len;
        l->rx_state = ISOTP_IDLE;
        return ISOTP_EV_RX_DONE;
    }
    if (type == 1u) { /* first frame */
        if (dlc < 8u) {
            return ISOTP_EV_NONE;
        }
        uint16_t len = (uint16_t)(((d[0] & 0x0Fu) << 8) | d[1]);
        if (len == 0u || len > l->rx_cap) { /* 0 = escape for > 4095 bytes */
            send_fc(l, 2u);                 /* FW-ISOTP-05: Overflow */
            l->rx_state = ISOTP_IDLE;
            l->err_overflow++;
            return ISOTP_EV_RX_OVERFLOW;
        }
        if (len <= 7u) {
            return ISOTP_EV_NONE; /* must have been a single frame */
        }
        memcpy(l->rx_buf, &d[2], 6u);
        l->rx_len = len;
        l->rx_pos = 6u;
        l->rx_sn = 1u;
        l->rx_bs_left = l->cfg_bs;
        l->rx_state = ISOTP_RX_WAIT_CF;
        l->rx_deadline = now + l->n_cr_ms;
        send_fc(l, 0u);
        return ISOTP_EV_NONE;
    }
    if (type == 2u) { /* consecutive frame */
        if (l->rx_state != ISOTP_RX_WAIT_CF) {
            return ISOTP_EV_NONE; /* unexpected: ignore */
        }
        if ((d[0] & 0x0Fu) != l->rx_sn) { /* FW-ISOTP-03 */
            l->rx_state = ISOTP_IDLE;
            l->err_seq++;
            return ISOTP_EV_RX_ABORT;
        }
        uint16_t n = (uint16_t)(l->rx_len - l->rx_pos);
        if (n > 7u) {
            n = 7u;
        }
        if (dlc < n + 1u) {
            return ISOTP_EV_NONE;
        }
        memcpy(&l->rx_buf[l->rx_pos], &d[1], n);
        l->rx_pos = (uint16_t)(l->rx_pos + n);
        l->rx_sn = (uint8_t)((l->rx_sn + 1u) & 0x0Fu);
        if (l->rx_pos >= l->rx_len) {
            l->rx_state = ISOTP_IDLE;
            return ISOTP_EV_RX_DONE;
        }
        l->rx_deadline = now + l->n_cr_ms;
        if (l->cfg_bs != 0u && --l->rx_bs_left == 0u) {
            l->rx_bs_left = l->cfg_bs;
            send_fc(l, 0u);
        }
        return ISOTP_EV_NONE;
    }
    return ISOTP_EV_NONE; /* flow control is handled by the sender side */
}

static isotp_event_t fc_frame(isotp_link_t *l, const uint8_t *d, uint32_t now)
{
    if (l->tx_state != ISOTP_TX_WAIT_FC) {
        return ISOTP_EV_NONE;
    }
    uint8_t fs = d[0] & 0x0Fu;
    if (fs == 1u) { /* WAIT: restart N_Bs */
        l->tx_deadline = now + l->n_bs_ms;
        return ISOTP_EV_NONE;
    }
    if (fs != 0u) { /* Overflow or reserved: abort */
        l->tx_state = ISOTP_IDLE;
        return ISOTP_EV_TX_ABORT;
    }
    l->tx_bs = d[1];
    l->tx_bs_left = d[1];
    l->tx_stmin = isotp_stmin_ms(d[2]);
    l->tx_state = ISOTP_TX_SENDING;
    l->tx_next = now; /* first CF may go at once */
    return isotp_poll(l, now);
}

isotp_event_t isotp_on_frame(isotp_link_t *l, const uint8_t *data, uint8_t dlc, uint32_t now)
{
    if (dlc == 0u) {
        return ISOTP_EV_NONE;
    }
    l->frames_in++;
    if ((data[0] >> 4) == 3u) {
        return dlc >= 3u ? fc_frame(l, data, now) : ISOTP_EV_NONE;
    }
    return rx_frame(l, data, dlc, now);
}

int isotp_send(isotp_link_t *l, const uint8_t *data, uint16_t len, uint32_t now)
{
    if (l->tx_state != ISOTP_IDLE || len == 0u || len > ISOTP_BUF_SIZE) {
        return -1;
    }
    uint8_t f[8];
    memset(f, PAD, sizeof f);
    if (len <= 7u) {
        f[0] = (uint8_t)len;
        memcpy(&f[1], data, len);
        out(l, f);
        return 0;
    }
    memcpy(l->tx_buf, data, len);
    l->tx_len = len;
    f[0] = (uint8_t)(0x10u | (len >> 8));
    f[1] = (uint8_t)len;
    memcpy(&f[2], data, 6u);
    l->tx_pos = 6u;
    l->tx_sn = 1u;
    l->tx_state = ISOTP_TX_WAIT_FC;
    l->tx_deadline = now + l->n_bs_ms;
    out(l, f);
    return 0;
}

isotp_event_t isotp_poll(isotp_link_t *l, uint32_t now)
{
    if (l->rx_state == ISOTP_RX_WAIT_CF && after(now, l->rx_deadline)) {
        l->rx_state = ISOTP_IDLE; /* N_Cr expired */
        l->err_timeout++;
        return ISOTP_EV_RX_ABORT;
    }
    if (l->tx_state == ISOTP_TX_WAIT_FC && after(now, l->tx_deadline)) {
        l->tx_state = ISOTP_IDLE; /* N_Bs expired */
        l->err_timeout++;
        return ISOTP_EV_TX_ABORT;
    }
    while (l->tx_state == ISOTP_TX_SENDING && after(now, l->tx_next)) {
        uint8_t f[8];
        memset(f, PAD, sizeof f);
        uint16_t n = (uint16_t)(l->tx_len - l->tx_pos);
        if (n > 7u) {
            n = 7u;
        }
        f[0] = (uint8_t)(0x20u | l->tx_sn);
        memcpy(&f[1], &l->tx_buf[l->tx_pos], n);
        out(l, f);
        l->tx_pos = (uint16_t)(l->tx_pos + n);
        l->tx_sn = (uint8_t)((l->tx_sn + 1u) & 0x0Fu);
        if (l->tx_pos >= l->tx_len) {
            l->tx_state = ISOTP_IDLE;
            return ISOTP_EV_TX_DONE;
        }
        if (l->tx_bs != 0u && --l->tx_bs_left == 0u) {
            l->tx_state = ISOTP_TX_WAIT_FC;
            l->tx_deadline = now + l->n_bs_ms;
            break;
        }
        l->tx_next = now + l->tx_stmin;
        if (l->tx_stmin != 0u) {
            break; /* the next one is due later */
        }
    }
    return ISOTP_EV_NONE;
}

uint32_t isotp_next_due(const isotp_link_t *l, uint32_t now)
{
    uint32_t due = UINT32_MAX;
    if (l->rx_state == ISOTP_RX_WAIT_CF) {
        due = after(now, l->rx_deadline) ? 0u : l->rx_deadline - now;
    }
    if (l->tx_state == ISOTP_TX_WAIT_FC) {
        uint32_t d = after(now, l->tx_deadline) ? 0u : l->tx_deadline - now;
        due = d < due ? d : due;
    } else if (l->tx_state == ISOTP_TX_SENDING) {
        uint32_t d = after(now, l->tx_next) ? 0u : l->tx_next - now;
        due = d < due ? d : due;
    }
    return due;
}

bool isotp_tx_busy(const isotp_link_t *l) { return l->tx_state != ISOTP_IDLE; }
bool isotp_rx_busy(const isotp_link_t *l) { return l->rx_state != ISOTP_IDLE; }
