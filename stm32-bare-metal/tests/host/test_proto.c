/* SPDX-License-Identifier: Apache-2.0 */
/* UT-PROTO-01, UT-PROTO-02: request and response over a loopback transport,
 * resynchronisation and error counters. */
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

static bm_err_t h_echo(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                       size_t *rl)
{
    (void)p;
    (void)h;
    memcpy(r, b, len);
    *rl = len;
    return BM_OK;
}

static bm_err_t h_fail(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                       size_t *rl)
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_PROTO_01_request_response);
    RUN_TEST(test_UT_PROTO_02_resync);
    RUN_TEST(test_UT_PROTO_02_sizes);
    return UNITY_END();
}
