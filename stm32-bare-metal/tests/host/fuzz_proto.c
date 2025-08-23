/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-PROTO-03: fuzz the protocol decoder (BM-PROTO-06).
 *
 * Deterministic random and mutation fuzzing, run under ASan and UBSan:
 * random byte streams, valid frames with bit flips, truncations, inserted
 * delimiters and spliced frames are fed to bm_proto_rx_bytes/bm_proto_poll.
 * Any crash or sanitizer report fails the run. The input count is the first
 * argument (100,000 per push in CI, 10 million nightly via tools/fuzz.sh).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bm_proto.h"

static bm_proto_t s_p;
static size_t s_sent;

static size_t sink(const void *d, size_t n)
{
    (void)d;
    s_sent += n;
    return n;
}

static bm_err_t h_echo(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                       size_t *rl)
{
    (void)p;
    (void)h;
    memcpy(r, b, len > 255U ? 255U : len);
    *rl = len > 255U ? 255U : len;
    return BM_OK;
}

static const bm_proto_cmd_t k_cmds[] = {{BM_PT_PING, 0, true, h_echo}, {BM_PT_STATS, 2, true, h_echo}};

static uint32_t s_rng = 0x12345678UL;
static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

static size_t valid_frame(uint8_t *out)
{
    uint8_t body[256];
    uint8_t raw[BM_PROTO_MAX_RAW];
    const size_t len = rnd() % 257U;
    for (size_t i = 0; i < len; i++) {
        body[i] = (uint8_t)rnd();
    }
    const size_t rn = bm_proto_build((uint8_t)(rnd() % 4U), (uint8_t)rnd(), 0, body, len, raw, sizeof raw);
    const size_t n = bm_cobs_encode(raw, rn, out, BM_PROTO_MAX_WIRE);
    out[n] = 0;
    return n + 1;
}

int main(int argc, char **argv)
{
    const unsigned long count = (argc > 1) ? strtoul(argv[1], NULL, 0) : 100000UL;
    bm_proto_init(&s_p, k_cmds, 2, sink);
    uint8_t buf[2 * BM_PROTO_MAX_WIRE + 64];
    for (unsigned long i = 0; i < count; i++) {
        size_t n;
        switch (rnd() % 5U) {
        case 0: /* pure noise */
            n = rnd() % sizeof buf;
            for (size_t k = 0; k < n; k++) {
                buf[k] = (uint8_t)rnd();
            }
            break;
        case 1: /* valid frame with bit flips */
            n = valid_frame(buf);
            for (uint32_t f = rnd() % 4U; f > 0; f--) {
                buf[rnd() % n] ^= (uint8_t)(1U << (rnd() % 8U));
            }
            break;
        case 2: /* truncated */
            n = valid_frame(buf);
            n = rnd() % (n + 1U);
            break;
        case 3: /* two frames spliced at a random point */
            n = valid_frame(buf);
            {
                const size_t cut = rnd() % (n + 1U);
                n = cut + valid_frame(&buf[cut]);
            }
            break;
        default: /* valid */
            n = valid_frame(buf);
            break;
        }
        bm_proto_rx_bytes(&s_p, buf, n);
        bm_proto_poll(&s_p);
    }
    const bm_proto_stats_t *s = &s_p.stats;
    printf("fuzz_proto: %lu inputs, ok %u crc %u cobs %u oversize %u version %u short %u unknown %u overflow %u\n",
           count, (unsigned)s->frames_ok, (unsigned)s->crc_errors, (unsigned)s->cobs_errors, (unsigned)s->oversize,
           (unsigned)s->bad_version, (unsigned)s->too_short, (unsigned)s->unknown_type, (unsigned)s->rx_overflow);
    return (s->frames_ok > 0U) ? 0 : 1;
}
