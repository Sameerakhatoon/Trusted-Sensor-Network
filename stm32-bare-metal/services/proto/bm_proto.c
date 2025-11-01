/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_proto.h"

#include <string.h>

#include "bm_nvic.h"

void bm_proto_init(bm_proto_t *p, const bm_proto_cmd_t *cmds, size_t n_cmds, bm_proto_write_t write)
{
    (void)memset(p, 0, sizeof *p);
    (void)bm_ring_init(&p->rx, p->rx_mem, BM_PROTO_RX_RING);
    p->cmds = cmds;
    p->n_cmds = n_cmds;
    p->write = write;
}

void bm_proto_rx_bytes(bm_proto_t *p, const uint8_t *data, size_t len)
{
    const uint32_t n = bm_ring_put(&p->rx, data, (uint32_t)len);
    if (n < len) {
        p->stats.rx_overflow += (uint32_t)(len - n);
    }
}

size_t bm_proto_build(uint8_t type, uint8_t seq, uint8_t flags, const void *body, size_t len, uint8_t *raw, size_t cap)
{
    if ((len > BM_PROTO_MAX_BODY) || (cap < (len + BM_PROTO_HDR_LEN + BM_PROTO_CRC_LEN)) ||
        ((body == NULL) && (len > 0U))) {
        return 0U;
    }
    raw[0] = BM_PROTO_VERSION;
    raw[1] = type;
    raw[2] = seq;
    raw[3] = flags;
    if (len > 0U) {
        (void)memcpy(&raw[BM_PROTO_HDR_LEN], body, len);
    }
    const size_t n = BM_PROTO_HDR_LEN + len;
    bm_put_le32(&raw[n], bm_crc32(0U, raw, n));
    return n + BM_PROTO_CRC_LEN;
}

bm_err_t bm_proto_check(const uint8_t *raw, size_t raw_len, bm_proto_hdr_t *hdr, const uint8_t **body, size_t *body_len)
{
    if (raw_len < (BM_PROTO_HDR_LEN + BM_PROTO_CRC_LEN)) {
        return BM_ERR_RANGE;
    }
    if (raw_len > BM_PROTO_MAX_RAW) {
        return BM_ERR_NOSPACE;
    }
    const size_t n = raw_len - BM_PROTO_CRC_LEN;
    if (bm_crc32(0U, raw, n) != bm_get_le32(&raw[n])) {
        return BM_ERR_CRC;
    }
    if (raw[0] != BM_PROTO_VERSION) {
        return BM_ERR_STATE;
    }
    hdr->version = raw[0];
    hdr->type = raw[1];
    hdr->seq = raw[2];
    hdr->flags = raw[3];
    *body = &raw[BM_PROTO_HDR_LEN];
    *body_len = n - BM_PROTO_HDR_LEN;
    return BM_OK;
}

bm_err_t bm_proto_send(bm_proto_t *p, uint8_t type, uint8_t seq, uint8_t flags, const void *body, size_t len)
{
    const uint32_t prev = bm_crit_enter();
    bm_err_t err = BM_OK;
    const size_t raw_len = bm_proto_build(type, seq, flags, body, len, p->raw, sizeof p->raw);
    size_t wire_len = (raw_len > 0U) ? bm_cobs_encode(p->raw, raw_len, p->wire, sizeof p->wire - 1U) : 0U;
    if (wire_len == 0U) {
        err = BM_ERR_BADARG;
    } else {
        p->wire[wire_len++] = 0x00U;
        if ((p->write == NULL) || (p->write(p->wire, wire_len) != wire_len)) {
            p->stats.tx_dropped++;
            err = BM_ERR_NOSPACE;
        }
    }
    bm_crit_exit(prev);
    return err;
}

static const bm_proto_cmd_t *find_cmd(const bm_proto_t *p, uint8_t type)
{
    for (size_t i = 0U; i < p->n_cmds; i++) {
        if (p->cmds[i].type == type) {
            return &p->cmds[i];
        }
    }
    return NULL;
}

static void respond(bm_proto_t *p, const bm_proto_hdr_t *hdr, bm_err_t status, size_t extra)
{
    /* resp[0] is the status byte; the handler filled resp[1..extra]. */
    p->resp[0] = (uint8_t)(int8_t)status;
    p->stats.responses++;
    bm_ignore(bm_proto_send(p, hdr->type, hdr->seq, BM_PROTO_FLAG_RESPONSE, p->resp, extra + 1U));
}

static void handle_frame(bm_proto_t *p, const uint8_t *wire, size_t wire_len)
{
    static uint8_t raw[BM_PROTO_MAX_RAW];
    size_t raw_len = 0U;
    const bm_err_t derr = bm_cobs_decode(wire, wire_len, raw, sizeof raw, &raw_len);
    if (derr == BM_ERR_NOSPACE) {
        p->stats.oversize++;
        return;
    }
    if (derr != BM_OK) {
        p->stats.cobs_errors++;
        return;
    }
    bm_proto_hdr_t hdr;
    const uint8_t *body = NULL;
    size_t len = 0U;
    const bm_err_t cerr = bm_proto_check(raw, raw_len, &hdr, &body, &len);
    if (cerr == BM_ERR_RANGE) {
        p->stats.too_short++;
        return;
    }
    if (cerr == BM_ERR_NOSPACE) {
        p->stats.oversize++;
        return;
    }
    if (cerr == BM_ERR_CRC) {
        p->stats.crc_errors++;
        return;
    }
    if (cerr != BM_OK) {
        p->stats.bad_version++;
        return;
    }
    p->stats.frames_ok++;
    if ((hdr.flags & BM_PROTO_FLAG_RESPONSE) != 0U) {
        return; /* not a request */
    }
    const bm_proto_cmd_t *cmd = find_cmd(p, hdr.type);
    if ((cmd == NULL) || (cmd->handler == NULL)) {
        p->stats.unknown_type++;
        respond(p, &hdr, BM_ERR_UNSUPPORTED, 0U);
        return;
    }
    if (len < cmd->min_len) {
        respond(p, &hdr, BM_ERR_BADARG, 0U);
        return;
    }
    size_t extra = 0U;
    const bm_err_t st = cmd->handler(p, &hdr, body, len, &p->resp[1], &extra);
    if (extra > (BM_PROTO_MAX_BODY - 1U)) {
        extra = BM_PROTO_MAX_BODY - 1U;
    }
    respond(p, &hdr, st, extra);
}

void bm_proto_poll(bm_proto_t *p)
{
    uint8_t chunk[64];
    uint32_t n = bm_ring_get(&p->rx, chunk, sizeof chunk);
    for (; n > 0U; n = bm_ring_get(&p->rx, chunk, sizeof chunk)) {
        for (uint32_t i = 0U; i < n; i++) {
            const uint8_t b = chunk[i];
            if (b == 0x00U) {
                if (p->acc_overflow) {
                    p->stats.oversize++;
                } else if (p->acc_len > 0U) {
                    handle_frame(p, p->acc, p->acc_len);
                } else {
                    /* empty frame: repeated delimiters, ignore */
                }
                p->acc_len = 0U;
                p->acc_overflow = false;
            } else if (p->acc_len < sizeof p->acc) {
                p->acc[p->acc_len++] = b;
            } else {
                p->acc_overflow = true; /* resynchronise at the next 0x00 */
            }
        }
    }
}
