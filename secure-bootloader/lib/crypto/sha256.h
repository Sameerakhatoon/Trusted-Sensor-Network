/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SHA-256 written from FIPS 180-4 (sections 4.1.2, 4.2.2, 5.1.1, 5.3.3,
 * 6.2). Streaming interface so that the bootloader can hash a 384 KB slot
 * straight out of memory-mapped flash in 4 KB steps (SB-CRY-02).
 */
#ifndef TSN_SHA256_H
#define TSN_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define SHA256_DIGEST_LEN 32u
#define SHA256_BLOCK_LEN  64u

typedef struct {
    uint32_t h[8];
    uint64_t total_len;          /* bytes hashed so far */
    uint8_t  buf[SHA256_BLOCK_LEN];
    uint32_t fill;               /* bytes waiting in buf */
} sha256_ctx_t;

void sha256_init(sha256_ctx_t *ctx);
void sha256_update(sha256_ctx_t *ctx, const uint8_t *data, size_t len);
void sha256_final(sha256_ctx_t *ctx, uint8_t out[SHA256_DIGEST_LEN]);
void sha256(const uint8_t *data, size_t len, uint8_t out[SHA256_DIGEST_LEN]);

#endif /* TSN_SHA256_H */
