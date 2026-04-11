/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Key certificate (KCRT, 112 bytes, spec s6.9.3). A fixed binary layout
 * instead of X.509, because a DER parser in an immutable 32 KB first stage
 * would be the riskiest code in it.
 *
 *   0x00 magic "KCRT"   0x04 version   0x05 root_index   0x06 key_usage
 *   0x07 flags (DEV)    0x08 key_serial 0x0A board_id    0x0C reserved
 *   0x10 public key (32)                0x30 signature (64) by the root
 *        over "TSN1-KC" || bytes 0x00 to 0x2F
 */
#include <string.h>

#include "ed25519_port.h"
#include "image.h"

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

uint8_t keycert_parse(const uint8_t raw[KCRT_SIZE], keycert_t *out)
{
    out->magic = rd32(&raw[0x00]);
    out->version = raw[0x04];
    out->root_index = raw[0x05];
    out->key_usage = raw[0x06];
    out->flags = raw[0x07];
    out->key_serial = rd16(&raw[0x08]);
    out->board_id = rd16(&raw[0x0A]);
    out->reserved = rd32(&raw[0x0C]);
    out->public_key = &raw[0x10];
    out->signature = &raw[0x30];
    out->raw = raw;

    if ((out->magic != KCRT_MAGIC) || (out->version != KCRT_VERSION) ||
        (out->root_index >= TSN_ROOT_COUNT) ||
        ((out->key_usage & (uint8_t)~(KCRT_USAGE_APP | KCRT_USAGE_GOLDEN | KCRT_USAGE_DIAG)) != 0u) ||
        (out->key_usage == 0u) || ((out->flags & (uint8_t)~KCRT_FLAG_DEV) != 0u) ||
        (out->key_serial == 0u) || (out->reserved != 0u)) {
        return RSN_CERT_FORMAT;
    }
    return RSN_OK;
}

/* Chain checks in the order of the reason table: revoked root, usage,
 * serial floor, DEV in production, then the root's signature. */
uint8_t keycert_check(const keycert_t *kc, uint8_t needed_usage, const verify_policy_t *pol)
{
    uint8_t msg[7u + KCRT_SIGNED_LEN];

    if ((kc->board_id != KCRT_BOARD_ANY) && (kc->board_id != pol->board_id)) {
        return RSN_HW_ID;
    }
    if ((pol->root_revoked_mask & (uint8_t)(1u << kc->root_index)) != 0u) {
        return RSN_ROOT_REVOKED;
    }
    if ((kc->key_usage & needed_usage) == 0u) {
        return RSN_KEY_USAGE;
    }
    if (kc->key_serial < pol->key_serial_floor) {
        return RSN_KEY_REVOKED;
    }
    if (pol->production && ((kc->flags & KCRT_FLAG_DEV) != 0u)) {
        return RSN_DEV_KEY;
    }
    (void)memcpy(msg, CTX_KC, 7u);
    (void)memcpy(&msg[7], kc->raw, KCRT_SIGNED_LEN);
    if (ed25519_verify(kc->signature, pol->roots[kc->root_index], msg, sizeof(msg)) !=
        FIH_SUCCESS) {
        return RSN_CERT_SIG;
    }
    return RSN_OK;
}
