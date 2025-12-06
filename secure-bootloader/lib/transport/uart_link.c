/* SPDX-License-Identifier: Apache-2.0 */
#include "uart_link.h"

#include <string.h>

#include "crc32.h"

void uart_link_init(uart_link_t *l, link_rx_cb_t rx, link_tx_fn_t tx, void *ctx)
{
    (void)memset(l, 0, sizeof(*l));
    l->rx = rx;
    l->tx = tx;
    l->ctx = ctx;
}

static void frame_done(uart_link_t *l)
{
    size_t dlen = 0u;
    if (l->overflow || (l->n == 0u)) {
        if (l->overflow) {
            l->discards++;
        }
        return; /* an empty frame is just a resync delimiter */
    }
    if (cobs_decode(l->enc, l->n, l->dec, sizeof(l->dec), &dlen) != COBS_OK) {
        l->discards++;
        return;
    }
    if (dlen < 5u) {
        l->discards++;
        return;
    }
    uint32_t got = (uint32_t)l->dec[dlen - 4u] | ((uint32_t)l->dec[dlen - 3u] << 8) |
                   ((uint32_t)l->dec[dlen - 2u] << 16) | ((uint32_t)l->dec[dlen - 1u] << 24);
    if (got != crc32(l->dec, dlen - 4u)) {
        l->discards++;
        return;
    }
    l->frames++;
    if (l->rx != NULL) {
        l->rx(l->dec[0], &l->dec[1], dlen - 5u, l->ctx);
    }
}

void uart_link_feed(uart_link_t *l, const uint8_t *d, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        if (d[i] == 0u) {
            frame_done(l);
            l->n = 0u;
            l->overflow = false;
        } else if (l->n < sizeof(l->enc)) {
            l->enc[l->n] = d[i];
            l->n++;
        } else {
            l->overflow = true; /* longer than any valid frame */
        }
    }
}

int uart_link_send(uart_link_t *l, uint8_t type, const uint8_t *data, size_t len)
{
    static uint8_t raw[LINK_MAX_FRAME];
    static uint8_t enc[LINK_MAX_ENC];
    if ((len + 5u) > sizeof(raw)) {
        return -1;
    }
    raw[0] = type;
    if (len > 0u) {
        (void)memcpy(&raw[1], data, len);
    }
    uint32_t c = crc32(raw, len + 1u);
    raw[len + 1u] = (uint8_t)c;
    raw[len + 2u] = (uint8_t)(c >> 8);
    raw[len + 3u] = (uint8_t)(c >> 16);
    raw[len + 4u] = (uint8_t)(c >> 24);
    /* A delimiter before the frame as well as after it: whatever the
     * application printed before a reset (plain text, no 0x00) is then
     * closed off as one bad frame and the next frame decodes cleanly.
     * Found in EM-07, where the banner followed the test image's text. */
    enc[0] = 0u;
    size_t e = cobs_encode(raw, len + 5u, &enc[1], sizeof(enc) - 2u);
    if (e == 0u) {
        return -1;
    }
    enc[e + 1u] = 0u;
    l->tx(enc, e + 2u, l->ctx);
    return 0;
}
