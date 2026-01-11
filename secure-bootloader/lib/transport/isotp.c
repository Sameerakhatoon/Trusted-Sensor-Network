/* SPDX-License-Identifier: Apache-2.0 */
#include "isotp.h"

#include <string.h>

#define PCI_SF  0x0u
#define PCI_FF  0x1u
#define PCI_CF  0x2u
#define PCI_FC  0x3u
#define FC_CTS  0x0u
#define FC_WAIT 0x1u
#define FC_OVFL 0x2u

static uint32_t now(const isotp_ctx_t *c)
{
    return c->clk->now_ms(c->clk->ctx);
}

static bool expired(uint32_t t, uint32_t deadline)
{
    return (int32_t)(t - deadline) >= 0;
}

static int send_raw(isotp_ctx_t *c, const uint8_t *bytes, uint8_t n)
{
    can_frame_t f;
    f.id = c->cfg.tx_id;
    f.dlc = 8u; /* SB-ISO-03: always DLC 8, padded */
    (void)memset(f.data, c->cfg.pad, sizeof(f.data));
    (void)memcpy(f.data, bytes, n);
    return c->can->send(c->can->ctx, &f);
}

static void send_fc(isotp_ctx_t *c, uint8_t fs)
{
    uint8_t fc[3];
    fc[0] = (uint8_t)((PCI_FC << 4) | fs);
    fc[1] = c->cfg.bs;
    fc[2] = c->cfg.stmin;
    (void)send_raw(c, fc, 3u);
}

/* STmin encoding (ISO 15765-2): 0x00..0x7F ms, 0xF1..0xF9 100..900 us
 * (rounded up to 1 ms here), anything else reserved: use 127 ms. */
static uint32_t stmin_ms(uint8_t v)
{
    uint32_t ms = 127u;
    if (v <= 0x7Fu) {
        ms = v;
    } else if ((v >= 0xF1u) && (v <= 0xF9u)) {
        ms = 1u;
    } else {
        ms = 127u;
    }
    return ms;
}

void isotp_init(isotp_ctx_t *c, const isotp_cfg_t *cfg, const can_if_t *can, const clock_if_t *clk)
{
    (void)memset(c, 0, sizeof(*c));
    c->cfg = *cfg;
    c->can = can;
    c->clk = clk;
    c->state = ISOTP_IDLE;
}

static void rx_frame(isotp_ctx_t *c, const can_frame_t *f, bool functional)
{
    uint8_t pci = (uint8_t)(f->data[0] >> 4);
    if ((f->dlc < 1u) || (f->dlc > 8u)) {
        c->stats.ignored++;
        return;
    }
    if (pci == PCI_SF) {
        uint8_t len = (uint8_t)(f->data[0] & 0x0Fu);
        if ((len == 0u) || (len > 7u) || ((uint8_t)(len + 1u) > f->dlc)) {
            c->stats.ignored++;
            return;
        }
        if (c->rx_ready) {
            c->stats.ignored++; /* previous message not consumed yet */
            return;
        }
        (void)memcpy(c->rx_buf, &f->data[1], len);
        c->rx_len = len;
        c->rx_ready = true;
        c->rx_functional = functional;
        if (c->state == ISOTP_RX_CF) {
            c->state = ISOTP_IDLE; /* a new SF aborts a reception in progress */
        }
        return;
    }
    if (functional) {
        c->stats.ignored++; /* only single frames are valid functionally */
        return;
    }
    if (pci == PCI_FF) {
        uint16_t len = (uint16_t)(((uint16_t)(f->data[0] & 0x0Fu) << 8) | f->data[1]);
        if ((f->dlc < 8u) || (len < 8u) || c->rx_ready) {
            c->stats.ignored++;
            return;
        }
        if (len > ISOTP_MAX_PDU) {
            send_fc(c, FC_OVFL); /* SB-ISO-04 */
            c->stats.rx_overflow++;
            if (c->state == ISOTP_RX_CF) {
                c->state = ISOTP_IDLE;
            }
            return;
        }
        (void)memcpy(c->rx_buf, &f->data[2], 6u);
        c->rx_len = len;
        c->rx_got = 6u;
        c->rx_sn = 1u;
        c->rx_block = 0u;
        c->state = ISOTP_RX_CF;
        c->rx_deadline = now(c) + c->cfg.n_cr_ms;
        send_fc(c, FC_CTS);
        return;
    }
    if (pci == PCI_CF) {
        if (c->state != ISOTP_RX_CF) {
            c->stats.ignored++;
            return;
        }
        if ((uint8_t)(f->data[0] & 0x0Fu) != c->rx_sn) {
            c->stats.rx_seq_error++; /* SB-ISO-06: abort */
            c->state = ISOTP_IDLE;
            return;
        }
        uint16_t want = (uint16_t)(c->rx_len - c->rx_got);
        uint16_t n = (want < 7u) ? want : 7u;
        if ((uint16_t)(f->dlc - 1u) < n) {
            c->stats.ignored++;
            c->state = ISOTP_IDLE;
            return;
        }
        (void)memcpy(&c->rx_buf[c->rx_got], &f->data[1], n);
        c->rx_got = (uint16_t)(c->rx_got + n);
        c->rx_sn = (uint8_t)((c->rx_sn + 1u) & 0x0Fu);
        c->rx_deadline = now(c) + c->cfg.n_cr_ms;
        if (c->rx_got >= c->rx_len) {
            c->state = ISOTP_IDLE;
            c->rx_ready = true;
            c->rx_functional = false;
        } else if (c->cfg.bs != 0u) {
            c->rx_block++;
            if (c->rx_block >= c->cfg.bs) {
                c->rx_block = 0u;
                send_fc(c, FC_CTS);
            }
        } else {
            /* BS 0: no further flow control */
        }
        return;
    }
    if (pci == PCI_FC) {
        if (c->state != ISOTP_TX_WAIT_FC) {
            c->stats.ignored++;
            return;
        }
        uint8_t fs = (uint8_t)(f->data[0] & 0x0Fu);
        if (fs == FC_CTS) {
            c->tx_bs = f->data[1];
            c->tx_stmin_ms = stmin_ms(f->data[2]);
            c->tx_block = 0u;
            c->state = ISOTP_TX_CF;
            c->tx_last = now(c) - c->tx_stmin_ms; /* first CF may go at once */
        } else if (fs == FC_WAIT) {
            c->tx_deadline = now(c) + c->cfg.n_bs_ms;
        } else {
            c->stats.tx_aborted++;
            c->state = ISOTP_IDLE;
        }
        return;
    }
    c->stats.ignored++;
}

void isotp_on_frame(isotp_ctx_t *c, const can_frame_t *f)
{
    if (f->id == c->cfg.rx_id) {
        rx_frame(c, f, false);
    } else if (f->id == c->cfg.func_id) {
        rx_frame(c, f, true);
    } else {
        /* not addressed to this node */
    }
}

int isotp_send(isotp_ctx_t *c, const uint8_t *data, size_t len)
{
    if ((len == 0u) || (len > ISOTP_MAX_PDU)) {
        return -1;
    }
    if ((c->state == ISOTP_TX_WAIT_FC) || (c->state == ISOTP_TX_CF)) {
        return -2;
    }
    if (len <= 7u) {
        uint8_t sf[8];
        sf[0] = (uint8_t)len;
        (void)memcpy(&sf[1], data, len);
        return (send_raw(c, sf, (uint8_t)(len + 1u)) == 0) ? 0 : -2;
    }
    (void)memcpy(c->tx_buf, data, len);
    c->tx_len = (uint16_t)len;
    uint8_t ff[8];
    ff[0] = (uint8_t)((PCI_FF << 4) | ((len >> 8) & 0x0Fu));
    ff[1] = (uint8_t)len;
    (void)memcpy(&ff[2], data, 6u);
    if (send_raw(c, ff, 8u) != 0) {
        return -2;
    }
    c->tx_off = 6u;
    c->tx_sn = 1u;
    c->state = ISOTP_TX_WAIT_FC;
    c->tx_deadline = now(c) + c->cfg.n_bs_ms;
    return 0;
}

bool isotp_rx_ready(isotp_ctx_t *c, const uint8_t **data, size_t *len, bool *functional)
{
    if (!c->rx_ready) {
        return false;
    }
    c->rx_ready = false;
    *data = c->rx_buf;
    *len = c->rx_len;
    if (functional != NULL) {
        *functional = c->rx_functional;
    }
    return true;
}

void isotp_tick(isotp_ctx_t *c)
{
    uint32_t t = now(c);
    if ((c->state == ISOTP_RX_CF) && expired(t, c->rx_deadline)) {
        c->stats.rx_timeout++; /* N_Cr */
        c->state = ISOTP_IDLE;
    }
    if ((c->state == ISOTP_TX_WAIT_FC) && expired(t, c->tx_deadline)) {
        c->stats.tx_timeout++; /* N_Bs */
        c->state = ISOTP_IDLE;
    }
    while (c->state == ISOTP_TX_CF) {
        if ((t - c->tx_last) < c->tx_stmin_ms) {
            break; /* SB-ISO-05: honour the tester's STmin */
        }
        uint8_t cf[8];
        uint16_t n = (uint16_t)(c->tx_len - c->tx_off);
        n = (n < 7u) ? n : 7u;
        cf[0] = (uint8_t)((PCI_CF << 4) | c->tx_sn);
        (void)memcpy(&cf[1], &c->tx_buf[c->tx_off], n);
        if (send_raw(c, cf, (uint8_t)(n + 1u)) != 0) {
            break; /* mailboxes full: retry on the next tick */
        }
        c->tx_off = (uint16_t)(c->tx_off + n);
        c->tx_sn = (uint8_t)((c->tx_sn + 1u) & 0x0Fu);
        c->tx_last = t;
        if (c->tx_off >= c->tx_len) {
            c->state = ISOTP_IDLE;
        } else if (c->tx_bs != 0u) {
            c->tx_block++;
            if (c->tx_block >= c->tx_bs) {
                c->state = ISOTP_TX_WAIT_FC;
                c->tx_deadline = t + c->cfg.n_bs_ms;
            }
        } else {
            /* BS 0 */
        }
        if (c->tx_stmin_ms != 0u) {
            break;
        }
    }
}

bool isotp_tx_idle(const isotp_ctx_t *c)
{
    return (c->state != ISOTP_TX_WAIT_FC) && (c->state != ISOTP_TX_CF);
}
