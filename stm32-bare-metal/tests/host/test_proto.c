/* SPDX-License-Identifier: Apache-2.0 */
/* UT-PROTO-01, UT-PROTO-02, UT-PROTO-04: request and response over a
 * loopback transport, resynchronisation, error counters and the edge cases
 * of the frame helpers, the transport and the command table. */
#include <string.h>

#include "unity.h"

#include "bm_proto.h"
#include "bm_regs.h"
#include "test_support.h"

static bm_proto_t s_p;
static uint8_t s_out[8192];
static size_t s_out_n;

static size_t loop_write(const void *d, size_t n)
{
    if (s_out_n + n > sizeof s_out) {
        return 0;
    }
    memcpy(&s_out[s_out_n], d, n);
    s_out_n += n;
    return n;
}

static bm_err_t h_echo(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    (void)p;
    (void)h;
    memcpy(r, b, len);
    *rl = len;
    return BM_OK;
}

static bm_err_t h_fail(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    (void)p;
    (void)h;
    (void)b;
    (void)len;
    (void)r;
    *rl = 0;
    return BM_ERR_NACK;
}

static const bm_proto_cmd_t k_cmds[] = {
    {BM_PT_PING, 0, true, h_echo},
    {BM_PT_I2C_XFER, 3, false, h_fail},
};

/* Encode a frame as the host would (bm_proto_build + COBS + 0x00). */
static size_t host_frame(uint8_t type, uint8_t seq, uint8_t flags, const void *body, size_t len, uint8_t *out)
{
    uint8_t raw[BM_PROTO_MAX_RAW + 8];
    const size_t rn = bm_proto_build(type, seq, flags, body, len, raw, sizeof raw);
    TEST_ASSERT_TRUE(rn > 0);
    const size_t n = bm_cobs_encode(raw, rn, out, BM_PROTO_MAX_WIRE);
    out[n] = 0;
    return n + 1;
}

/* Decode every frame in s_out. */
static size_t parse_out(bm_proto_hdr_t *hdrs, uint8_t bodies[][BM_PROTO_MAX_BODY], size_t *lens, size_t max)
{
    size_t count = 0;
    size_t start = 0;
    for (size_t i = 0; i < s_out_n && count < max; i++) {
        if (s_out[i] != 0) {
            continue;
        }
        uint8_t raw[BM_PROTO_MAX_RAW];
        size_t rn = 0;
        TEST_ASSERT_EQUAL(BM_OK, bm_cobs_decode(&s_out[start], i - start, raw, sizeof raw, &rn));
        const uint8_t *body = NULL;
        TEST_ASSERT_EQUAL(BM_OK, bm_proto_check(raw, rn, &hdrs[count], &body, &lens[count]));
        memcpy(bodies[count], body, lens[count]);
        count++;
        start = i + 1;
    }
    return count;
}

void setUp(void)
{
    bm_test_reset();
    bm_proto_init(&s_p, k_cmds, 2, loop_write);
    s_out_n = 0;
}

void tearDown(void)
{
}

/* UT-PROTO-01: one response per request, same seq, status first;
 * unsolicited flag and seq 0 on device frames. */
static void test_UT_PROTO_01_request_response(void)
{
    uint8_t w[BM_PROTO_MAX_WIRE + 1];
    const uint8_t ping[] = {1, 2, 0, 3};
    size_t n = host_frame(BM_PT_PING, 42, 0, ping, sizeof ping, w);
    bm_proto_rx_bytes(&s_p, w, n);
    n = host_frame(BM_PT_I2C_XFER, 43, 0, ping, 3, w);
    bm_proto_rx_bytes(&s_p, w, n);
    n = host_frame(BM_PT_I2C_XFER, 44, 0, ping, 1, w); /* shorter than min_len */
    bm_proto_rx_bytes(&s_p, w, n);
    n = host_frame(0x7E, 45, 0, NULL, 0, w); /* unknown type */
    bm_proto_rx_bytes(&s_p, w, n);
    bm_proto_poll(&s_p);
    TEST_ASSERT_EQUAL(BM_OK, bm_proto_send(&s_p, BM_PT_LOG, 0, BM_PROTO_FLAG_UNSOLICITED, "x", 1));

    bm_proto_hdr_t h[8];
    uint8_t b[8][BM_PROTO_MAX_BODY];
    size_t l[8];
    TEST_ASSERT_EQUAL_size_t(5, parse_out(h, b, l, 8));
    TEST_ASSERT_EQUAL(42, h[0].seq);
    TEST_ASSERT_EQUAL(BM_PROTO_FLAG_RESPONSE, h[0].flags);
    TEST_ASSERT_EQUAL_size_t(5, l[0]);
    TEST_ASSERT_EQUAL_HEX8(0, b[0][0]);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(ping, &b[0][1], 4);
    TEST_ASSERT_EQUAL(43, h[1].seq);
    TEST_ASSERT_EQUAL_INT8(BM_ERR_NACK, (int8_t)b[1][0]);
    TEST_ASSERT_EQUAL(44, h[2].seq);
    TEST_ASSERT_EQUAL_INT8(BM_ERR_BADARG, (int8_t)b[2][0]);
    TEST_ASSERT_EQUAL(45, h[3].seq);
    TEST_ASSERT_EQUAL_INT8(BM_ERR_UNSUPPORTED, (int8_t)b[3][0]);
    TEST_ASSERT_EQUAL(BM_PT_LOG, h[4].type);
    TEST_ASSERT_EQUAL(0, h[4].seq);
    TEST_ASSERT_EQUAL(BM_PROTO_FLAG_UNSOLICITED, h[4].flags);
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.unknown_type);
}

/* UT-PROTO-02: garbage, bad CRC, oversize and unknown version are each
 * counted once, and the next valid frame still decodes. */
static void test_UT_PROTO_02_resync(void)
{
    uint8_t w[BM_PROTO_MAX_WIRE + 1];
    const uint8_t garbage[] = {0x03, 0x11, 0x22, 0x00};
    bm_proto_rx_bytes(&s_p, garbage, sizeof garbage); /* COBS ok, too short */

    size_t n = host_frame(BM_PT_PING, 1, 0, "abc", 3, w);
    w[5] ^= 0x80; /* corrupt body byte 'a' (never makes a zero): CRC error */
    bm_proto_rx_bytes(&s_p, w, n);

    /* Unknown version, valid CRC. */
    uint8_t raw[16] = {2, BM_PT_PING, 2, 0};
    bm_put_le32(&raw[4], bm_crc32(0, raw, 4));
    uint8_t enc[32];
    size_t en = bm_cobs_encode(raw, 8, enc, sizeof enc);
    enc[en++] = 0;
    bm_proto_rx_bytes(&s_p, enc, en);

    /* Oversize: 400 non-zero bytes then a delimiter. */
    uint8_t big[401];
    memset(big, 0x41, 400);
    big[400] = 0;
    bm_proto_rx_bytes(&s_p, big, sizeof big);

    /* COBS error: a zero code cannot appear, so use a truncated block. */
    const uint8_t bad_cobs[] = {0x09, 0x01, 0x02, 0x00};
    bm_proto_rx_bytes(&s_p, bad_cobs, sizeof bad_cobs);

    n = host_frame(BM_PT_PING, 9, 0, "ok", 2, w);
    bm_proto_rx_bytes(&s_p, w, n);
    bm_proto_poll(&s_p);

    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.too_short);
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.crc_errors);
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.bad_version);
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.oversize);
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.cobs_errors);
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.frames_ok);
    bm_proto_hdr_t h[2];
    uint8_t b[2][BM_PROTO_MAX_BODY];
    size_t l[2];
    TEST_ASSERT_EQUAL_size_t(1, parse_out(h, b, l, 2));
    TEST_ASSERT_EQUAL(9, h[0].seq);
}

static void test_UT_PROTO_02_sizes(void)
{
    uint8_t body[257] = {0};
    uint8_t raw[BM_PROTO_MAX_RAW + 8];
    TEST_ASSERT_EQUAL_size_t(BM_PROTO_MAX_RAW, bm_proto_build(1, 1, 0, body, 256, raw, sizeof raw));
    TEST_ASSERT_EQUAL_size_t(0, bm_proto_build(1, 1, 0, body, 257, raw, sizeof raw));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_proto_send(&s_p, 1, 0, 0, body, 257));
    /* A 256-byte body frame fits the wire bound exactly. */
    uint8_t enc[BM_PROTO_MAX_WIRE];
    memset(body, 0x7F, 256);
    const size_t rn = bm_proto_build(1, 1, 0, body, 256, raw, sizeof raw);
    TEST_ASSERT_TRUE(bm_cobs_encode(raw, rn, enc, sizeof enc - 1U) + 1U <= BM_PROTO_MAX_WIRE);
}

static size_t s_short_by; /* the transport accepts this many bytes fewer */

static size_t short_write(const void *d, size_t n)
{
    (void)d;
    return n - s_short_by;
}

static bm_err_t h_big(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    (void)p;
    (void)h;
    (void)b;
    (void)len;
    for (size_t i = 0; i < BM_PROTO_MAX_BODY - 1U; i++) {
        r[i] = (uint8_t)(i + 1U);
    }
    *rl = 300; /* more than the response holds */
    return BM_OK;
}

static const bm_proto_cmd_t k_cmds_edge[] = {
    {BM_PT_STATS, 0, true, h_big}, {BM_PT_TEST_RUN, 0, false, NULL}, /* listed but compiled out of this image */
};

/* UT-PROTO-04 (BM-PROTO-03, BM-PROTO-04): the error paths around a valid
 * frame. Bytes beyond the receive ring are counted; build and check refuse
 * a short buffer, a missing body and an oversize frame; a transport that is
 * missing or takes fewer bytes counts a dropped frame; a frame flagged as a
 * response gets no reply; a table entry without a handler answers
 * UNSUPPORTED; a handler claiming more than the response holds is clamped
 * to a full 256-byte body; a frame whose COBS payload decodes past the
 * 264-byte limit is oversize; repeated delimiters are ignored. */
static void test_UT_PROTO_04_edges(void)
{
    /* Receive ring overflow. */
    static uint8_t flood[BM_PROTO_RX_RING + 10U];
    memset(flood, 0x00, sizeof flood); /* delimiters only: empty frames */
    bm_proto_rx_bytes(&s_p, flood, sizeof flood);
    TEST_ASSERT_EQUAL_UINT32(10, s_p.stats.rx_overflow);
    bm_proto_poll(&s_p);
    TEST_ASSERT_EQUAL_UINT32(0, s_p.stats.frames_ok);
    TEST_ASSERT_EQUAL_UINT32(0, s_p.stats.too_short + s_p.stats.cobs_errors + s_p.stats.oversize);
    TEST_ASSERT_EQUAL_size_t(0, s_out_n);

    /* Pure helpers: capacity, missing body, size limits. */
    uint8_t raw[BM_PROTO_MAX_RAW + 8];
    TEST_ASSERT_EQUAL_size_t(0, bm_proto_build(1, 1, 0, "abc", 3, raw, 3 + BM_PROTO_HDR_LEN + BM_PROTO_CRC_LEN - 1U));
    TEST_ASSERT_EQUAL_size_t(11, bm_proto_build(1, 1, 0, "abc", 3, raw, 11));
    TEST_ASSERT_EQUAL_size_t(0, bm_proto_build(1, 1, 0, NULL, 3, raw, sizeof raw));
    bm_proto_hdr_t hdr;
    const uint8_t *body = NULL;
    size_t blen = 0;
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_proto_check(raw, 7, &hdr, &body, &blen));
    TEST_ASSERT_EQUAL(BM_ERR_NOSPACE, bm_proto_check(raw, BM_PROTO_MAX_RAW + 1U, &hdr, &body, &blen));
    TEST_ASSERT_EQUAL(BM_OK, bm_proto_check(raw, 11, &hdr, &body, &blen));
    TEST_ASSERT_EQUAL_size_t(3, blen);
    TEST_ASSERT_EQUAL_PTR(&raw[BM_PROTO_HDR_LEN], body);

    /* Transport missing, then accepting one byte short. */
    bm_proto_init(&s_p, k_cmds, 2, NULL);
    TEST_ASSERT_EQUAL(BM_ERR_NOSPACE, bm_proto_send(&s_p, BM_PT_LOG, 0, BM_PROTO_FLAG_UNSOLICITED, "x", 1));
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.tx_dropped);
    bm_proto_init(&s_p, k_cmds, 2, short_write);
    s_short_by = 1U;
    TEST_ASSERT_EQUAL(BM_ERR_NOSPACE, bm_proto_send(&s_p, BM_PT_LOG, 0, BM_PROTO_FLAG_UNSOLICITED, "x", 1));
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.tx_dropped);
    s_short_by = 0U;
    TEST_ASSERT_EQUAL(BM_OK, bm_proto_send(&s_p, BM_PT_LOG, 0, BM_PROTO_FLAG_UNSOLICITED, "x", 1));
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.tx_dropped);

    /* Decoder edge cases on the loopback transport. */
    bm_proto_init(&s_p, k_cmds_edge, 2, loop_write);
    s_out_n = 0;
    uint8_t w[BM_PROTO_MAX_WIRE + 1];
    size_t n = host_frame(BM_PT_PING, 7, BM_PROTO_FLAG_RESPONSE, NULL, 0, w); /* not a request */
    bm_proto_rx_bytes(&s_p, w, n);
    n = host_frame(BM_PT_TEST_RUN, 8, 0, NULL, 0, w); /* no handler in this image */
    bm_proto_rx_bytes(&s_p, w, n);
    /* 265 raw bytes: the COBS frame (267 bytes) fits the collector but
     * decodes past the 264-byte frame limit. */
    uint8_t big[265];
    memset(big, 0x41, sizeof big);
    uint8_t enc[BM_PROTO_MAX_WIRE + 2];
    size_t en = bm_cobs_encode(big, sizeof big, enc, sizeof enc);
    TEST_ASSERT_EQUAL_size_t(BM_PROTO_MAX_WIRE, en);
    enc[en++] = 0;
    bm_proto_rx_bytes(&s_p, enc, en);
    n = host_frame(BM_PT_STATS, 9, 0, NULL, 0, w); /* oversized reply */
    bm_proto_rx_bytes(&s_p, w, n);
    bm_proto_poll(&s_p);

    TEST_ASSERT_EQUAL_UINT32(3, s_p.stats.frames_ok);
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.unknown_type);
    TEST_ASSERT_EQUAL_UINT32(1, s_p.stats.oversize);
    TEST_ASSERT_EQUAL_UINT32(2, s_p.stats.responses);
    bm_proto_hdr_t h[4];
    static uint8_t b[4][BM_PROTO_MAX_BODY];
    size_t l[4];
    TEST_ASSERT_EQUAL_size_t(2, parse_out(h, b, l, 4));
    TEST_ASSERT_EQUAL(8, h[0].seq);
    TEST_ASSERT_EQUAL_INT8(BM_ERR_UNSUPPORTED, (int8_t)b[0][0]);
    TEST_ASSERT_EQUAL_size_t(1, l[0]);
    TEST_ASSERT_EQUAL(9, h[1].seq);
    TEST_ASSERT_EQUAL_size_t(BM_PROTO_MAX_BODY, l[1]);
    TEST_ASSERT_EQUAL_HEX8(0, b[1][0]);
    TEST_ASSERT_EQUAL_UINT8(1, b[1][1]);
    TEST_ASSERT_EQUAL_UINT8(255, b[1][255]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_PROTO_01_request_response);
    RUN_TEST(test_UT_PROTO_02_resync);
    RUN_TEST(test_UT_PROTO_02_sizes);
    RUN_TEST(test_UT_PROTO_04_edges);
    return UNITY_END();
}
