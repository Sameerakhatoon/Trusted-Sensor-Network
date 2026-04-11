/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SHA-256 from FIPS 180-4. The round constants K are the first 32 bits of
 * the fractional parts of the cube roots of the first 64 primes (s4.2.2);
 * the initial hash value H(0) the same for the square roots of the first
 * eight primes (s5.3.3). Validated against the NIST CAVP byte vectors and
 * differentially against Python hashlib (UT-05).
 */
#include "sha256.h"

#include <string.h>

static const uint32_t k_sha256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u};

static inline uint32_t rotr(uint32_t x, uint32_t n)
{
    return (x >> n) | (x << (32u - n));
}

static inline uint32_t load_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void store_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* FIPS 180-4 s6.2.2: one 512-bit block. The message schedule is kept as a
 * 16-word ring to save 192 bytes of stack against the 64-word form. */
static void sha256_block(uint32_t h[8], const uint8_t *blk)
{
    uint32_t w[16];
    uint32_t a = h[0];
    uint32_t b = h[1];
    uint32_t c = h[2];
    uint32_t d = h[3];
    uint32_t e = h[4];
    uint32_t f = h[5];
    uint32_t g = h[6];
    uint32_t hh = h[7];

    for (uint32_t t = 0u; t < 64u; t++) {
        uint32_t wt;
        if (t < 16u) {
            wt = load_be32(&blk[t * 4u]);
        } else {
            uint32_t w15 = w[(t - 15u) & 15u];
            uint32_t w2 = w[(t - 2u) & 15u];
            uint32_t s0 = rotr(w15, 7u) ^ rotr(w15, 18u) ^ (w15 >> 3);
            uint32_t s1 = rotr(w2, 17u) ^ rotr(w2, 19u) ^ (w2 >> 10);
            wt = s1 + w[(t - 7u) & 15u] + s0 + w[(t - 16u) & 15u];
        }
        w[t & 15u] = wt;

        uint32_t big_s1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + big_s1 + ch + k_sha256[t] + wt;
        uint32_t big_s0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = big_s0 + maj;
        hh = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
}

void sha256_init(sha256_ctx_t *ctx)
{
    ctx->h[0] = 0x6a09e667u;
    ctx->h[1] = 0xbb67ae85u;
    ctx->h[2] = 0x3c6ef372u;
    ctx->h[3] = 0xa54ff53au;
    ctx->h[4] = 0x510e527fu;
    ctx->h[5] = 0x9b05688cu;
    ctx->h[6] = 0x1f83d9abu;
    ctx->h[7] = 0x5be0cd19u;
    ctx->total_len = 0u;
    ctx->fill = 0u;
}

void sha256_update(sha256_ctx_t *ctx, const uint8_t *data, size_t len)
{
    size_t i = 0u;
    ctx->total_len += (uint64_t)len;
    if (ctx->fill != 0u) {
        while ((i < len) && (ctx->fill < SHA256_BLOCK_LEN)) {
            ctx->buf[ctx->fill] = data[i];
            ctx->fill++;
            i++;
        }
        if (ctx->fill == SHA256_BLOCK_LEN) {
            sha256_block(ctx->h, ctx->buf);
            ctx->fill = 0u;
        }
    }
    /* Whole blocks straight from the caller's buffer (flash, on target). */
    while ((len - i) >= SHA256_BLOCK_LEN) {
        sha256_block(ctx->h, &data[i]);
        i += SHA256_BLOCK_LEN;
    }
    while (i < len) {
        ctx->buf[ctx->fill] = data[i];
        ctx->fill++;
        i++;
    }
}

/* FIPS 180-4 s5.1.1: append bit 1, zeros, then the 64-bit length in bits. */
void sha256_final(sha256_ctx_t *ctx, uint8_t out[SHA256_DIGEST_LEN])
{
    uint64_t bits = ctx->total_len * 8u;
    ctx->buf[ctx->fill] = 0x80u;
    ctx->fill++;
    if (ctx->fill > 56u) {
        (void)memset(&ctx->buf[ctx->fill], 0, SHA256_BLOCK_LEN - ctx->fill);
        sha256_block(ctx->h, ctx->buf);
        ctx->fill = 0u;
    }
    (void)memset(&ctx->buf[ctx->fill], 0, 56u - ctx->fill);
    store_be32(&ctx->buf[56], (uint32_t)(bits >> 32));
    store_be32(&ctx->buf[60], (uint32_t)bits);
    sha256_block(ctx->h, ctx->buf);
    for (uint32_t i = 0u; i < 8u; i++) {
        store_be32(&out[i * 4u], ctx->h[i]);
    }
    (void)memset(ctx, 0, sizeof(*ctx));
}

void sha256(const uint8_t *data, size_t len, uint8_t out[SHA256_DIGEST_LEN])
{
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}
