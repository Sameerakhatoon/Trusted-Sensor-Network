/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Measured boot: an event log of SHA-256 measurements plus a running
 * aggregate agg = SHA256(agg || digest) from 32 zero bytes, in the style
 * of a TPM PCR extend (SB-MEAS-02). Without a protected device key the
 * log is a report, not an attestation: a compromised application could
 * rewrite it (threat model TH-14).
 */
#include <stddef.h>
#include <string.h>

#include "boot_share.h"
#include "crc32.h"
#include "sha256.h"

void measure_begin(bl_boot_share_t *s)
{
    (void)memset(s, 0, sizeof(*s));
    s->magic = BSHR_MAGIC;
    s->version = (uint16_t)BSHR_VERSION;
    s->size = (uint16_t)sizeof(*s);
}

uint8_t bshr_reset_decode(uint32_t csr, int standby)
{
    uint8_t c = BSHR_RESET_UNKNOWN;
    if ((csr & BSHR_CSR_PORRSTF) != 0u) {
        c = BSHR_RESET_POR;
    } else if (standby != 0) {
        c = BSHR_RESET_STANDBY_WAKE;
    } else if ((csr & BSHR_CSR_BORRSTF) != 0u) {
        c = BSHR_RESET_BOR;
    } else if ((csr & BSHR_CSR_IWDGRSTF) != 0u) {
        c = BSHR_RESET_IWDG;
    } else if ((csr & BSHR_CSR_WWDGRSTF) != 0u) {
        c = BSHR_RESET_WWDG;
    } else if ((csr & BSHR_CSR_LPWRRSTF) != 0u) {
        c = BSHR_RESET_LOWPOWER;
    } else if ((csr & BSHR_CSR_SFTRSTF) != 0u) {
        c = BSHR_RESET_SOFTWARE;
    } else if ((csr & BSHR_CSR_PINRSTF) != 0u) {
        c = BSHR_RESET_PIN;
    } else {
        c = BSHR_RESET_UNKNOWN;
    }
    return c;
}

void measure_add(bl_boot_share_t *s, uint8_t type, const uint8_t digest[32])
{
    sha256_ctx_t c;
    if (s->n_events >= BSHR_EVENTS) {
        return;
    }
    s->event[s->n_events].type = type;
    (void)memcpy(s->event[s->n_events].digest, digest, 32u);
    s->n_events++;
    sha256_init(&c);
    sha256_update(&c, s->aggregate, 32u);
    sha256_update(&c, digest, 32u);
    sha256_final(&c, s->aggregate);
}

void measure_seal(bl_boot_share_t *s)
{
    s->crc32 = crc32((const uint8_t *)s, offsetof(bl_boot_share_t, crc32));
}

int measure_check(const bl_boot_share_t *s)
{
    uint8_t agg[32];
    sha256_ctx_t c;
    if ((s->magic != BSHR_MAGIC) || (s->size != sizeof(*s)) || (s->n_events > BSHR_EVENTS)) {
        return -1;
    }
    (void)memset(agg, 0, sizeof(agg));
    for (uint8_t i = 0u; i < s->n_events; i++) {
        sha256_init(&c);
        sha256_update(&c, agg, 32u);
        sha256_update(&c, s->event[i].digest, 32u);
        sha256_final(&c, agg);
    }
    if (memcmp(agg, s->aggregate, 32u) != 0) {
        return -2;
    }
    if (s->crc32 != crc32((const uint8_t *)s, offsetof(bl_boot_share_t, crc32))) {
        return -3;
    }
    return 0;
}
