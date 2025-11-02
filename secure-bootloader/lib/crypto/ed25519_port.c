/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Ed25519 check through Monocypher 4.0.2, plus encoding checks that
 * Monocypher leaves out.
 *
 * Wycheproof's current ed25519_test.json (testvectors_v1) marks as invalid
 * some signatures that Monocypher 4.0.2 accepts (found by UT-06):
 *   - tcId 151: R encodes y = 1 with the sign bit of x set. The only point
 *     with y = 1 has x = 0, so RFC 8032 s5.1.3 step 4 says decoding fails;
 *   - tcId 152 to 159: small-order public keys (the identity and the seven
 *     torsion points), with which anyone can forge;
 *   - tcId 160 to 180: mixed-order public keys (a prime-order point plus a
 *     torsion point).
 * This wrapper rejects non-canonical encodings (y >= p), the "negative
 * zero" x for R, and every small-order public key, before calling
 * Monocypher. It does not detect mixed-order keys: Monocypher's equation
 * is cofactored (it checks [8](sB - R - hA) = O, so a torsion component
 * of A drops out), and rejecting them would need a scalar multiplication
 * by the group order, which Monocypher does not expose.
 * In this design no attacker-chosen key ever reaches the verifier: keys
 * are either compiled-in roots or certified by a root, and `tsnsign cert`
 * refuses to certify a key that is not of prime order (TOOL-01). The 21
 * mixed-order vectors are listed as accepted-by-design in UT-06 and in
 * docs/threat-model.md.
 */
#include "ed25519_port.h"

#include "monocypher-ed25519.h"

/* Small-order points, compared with the sign bit masked so that both
 * signs match (list as published in libsodium's ed25519 small-order
 * check; each entry independently confirmed by [8]P == O in
 * tools/vectors/check_small_order.py). */
static const uint8_t k_small_order[7][32] = {
    /* 0 (order 4) */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 1 (order 1, the identity) */
    {0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* order 8 */
    {0x26, 0xe8, 0x95, 0x8f, 0xc2, 0xb2, 0x27, 0xb0, 0x45, 0xc3, 0xf4,
     0x89, 0xf2, 0xef, 0x98, 0xf0, 0xd5, 0xdf, 0xac, 0x05, 0xd3, 0xc6,
     0x33, 0x39, 0xb1, 0x38, 0x02, 0x88, 0x6d, 0x53, 0xfc, 0x05},
    /* order 8 */
    {0xc7, 0x17, 0x6a, 0x70, 0x3d, 0x4d, 0xd8, 0x4f, 0xba, 0x3c, 0x0b,
     0x76, 0x0d, 0x10, 0x67, 0x0f, 0x2a, 0x20, 0x53, 0xfa, 0x2c, 0x39,
     0xcc, 0xc6, 0x4e, 0xc7, 0xfd, 0x77, 0x92, 0xac, 0x03, 0x7a},
    /* p - 1 (order 2) */
    {0xec, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
     0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
     0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f},
    /* p (non-canonical 0) */
    {0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
     0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
     0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f},
    /* p + 1 (non-canonical 1) */
    {0xee, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
     0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
     0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f},
};

/* y (the low 255 bits) >= p = 2^255 - 19 */
static int y_noncanonical(const uint8_t e[32])
{
    if ((e[31] & 0x7Fu) != 0x7Fu) {
        return 0;
    }
    for (int i = 30; i >= 1; i--) {
        if (e[i] != 0xFFu) {
            return 0;
        }
    }
    return (e[0] >= 0xEDu) ? 1 : 0;
}

static int is_small_order(const uint8_t e[32])
{
    int found = 0;
    for (int k = 0; k < 7; k++) {
        unsigned diff = 0u;
        for (int i = 0; i < 31; i++) {
            diff |= (unsigned)(e[i] ^ k_small_order[k][i]);
        }
        diff |= (unsigned)((e[31] & 0x7Fu) ^ k_small_order[k][31]);
        found |= (diff == 0u) ? 1 : 0;
    }
    return found;
}

/* x = 0 happens only for y = 1 and y = p - 1; with the sign bit set the
 * encoding names no point (RFC 8032 s5.1.3 step 4). */
static int negative_zero_x(const uint8_t e[32])
{
    if ((e[31] & 0x80u) == 0u) {
        return 0;
    }
    return (is_small_order(e) && ((e[0] == 0x01u) || (e[0] == 0xECu)) &&
            ((e[0] == 0x01u) ? (e[1] == 0u) : (e[1] == 0xFFu)))
               ? 1
               : 0;
}

uint32_t ed25519_verify(const uint8_t sig[64], const uint8_t pk[32], const uint8_t *msg,
                        size_t len)
{
    uint32_t out = FIH_FAILURE;
    if (y_noncanonical(pk) || is_small_order(pk) || y_noncanonical(sig) ||
        negative_zero_x(sig)) {
        return FIH_FAILURE;
    }
    /* crypto_ed25519_check() returns 0 for a valid signature, -1
     * otherwise, and rejects S >= L itself. */
    if (crypto_ed25519_check(sig, pk, msg, len) == 0) {
        out = FIH_SUCCESS;
    }
    return out;
}
