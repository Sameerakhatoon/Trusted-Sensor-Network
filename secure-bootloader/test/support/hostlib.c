/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Flat C entry points for the Python tests (ctypes): the differential
 * SHA-256, CRC-32 and COBS checks of UT-05/UT-01, and TOOL-02, where every
 * image the Python tool signs, and every single-byte mutation of it, must
 * get the same verdict from the C verifier as from the Python one.
 */
#include <stdint.h>
#include <string.h>

#include "cobs.h"
#include "crc32.h"
#include "image.h"
#include "sha256.h"
#include "tsn_layout.h"

#define EXPORT __attribute__((visibility("default")))

EXPORT void tsn_host_sha256(const uint8_t *data, uint32_t len, uint8_t out[32]);
EXPORT uint32_t tsn_host_crc32(const uint8_t *data, uint32_t len);
EXPORT int tsn_host_cobs_roundtrip(const uint8_t *data, uint32_t len);
EXPORT int tsn_host_cobs_decode(const uint8_t *enc, uint32_t len, uint8_t *out, uint32_t cap);
EXPORT int tsn_host_cobs_decode(const uint8_t *enc, uint32_t len, uint8_t *out, uint32_t cap)
{
    size_t n = 0u;
    int rc = cobs_decode(enc, len, out, cap, &n);
    return (rc == COBS_OK) ? (int)n : rc;
}

EXPORT int tsn_host_verify(const uint8_t *img, uint32_t len, uint8_t slot, const uint8_t roots[96],
                           uint32_t app_floor, uint32_t golden_floor, uint32_t ks_floor,
                           uint32_t mask, int production, int install, uint8_t digest[32]);

void tsn_host_sha256(const uint8_t *data, uint32_t len, uint8_t out[32])
{
    sha256(data, len, out);
}

uint32_t tsn_host_crc32(const uint8_t *data, uint32_t len)
{
    return crc32(data, len);
}

int tsn_host_cobs_roundtrip(const uint8_t *data, uint32_t len)
{
    static uint8_t enc[COBS_MAX_ENCODED(4096u)];
    static uint8_t dec[4096];
    size_t n = 0u;
    if (len > 4096u) {
        return -1;
    }
    size_t e = cobs_encode(data, len, enc, sizeof(enc));
    if ((e == 0u) || (memchr(enc, 0, e) != NULL)) {
        return -2;
    }
    if ((cobs_decode(enc, e, dec, sizeof(dec), &n) != COBS_OK) || (n != len) ||
        ((len > 0u) && (memcmp(dec, data, len) != 0))) {
        return -3;
    }
    return (int)e;
}

int tsn_host_verify(const uint8_t *img, uint32_t len, uint8_t slot, const uint8_t roots[96],
                    uint32_t app_floor, uint32_t golden_floor, uint32_t ks_floor, uint32_t mask,
                    int production, int install, uint8_t digest[32])
{
    static uint8_t buf[TSN_SLOT_AB_SIZE];
    uint32_t size = tsn_slot_size(slot);
    if ((size == 0u) || (len > size)) {
        return -1;
    }
    (void)memset(buf, 0xFF, sizeof(buf));
    (void)memcpy(buf, img, len);
    verify_policy_t pol;
    (void)memset(&pol, 0, sizeof(pol));
    pol.roots = (const uint8_t(*)[32])roots;
    pol.board_id = TSN_BOARD_ID;
    pol.board_rev = 1u;
    pol.flash_kb = 1024u;
    pol.app_floor = app_floor;
    pol.golden_floor = golden_floor;
    pol.key_serial_floor = (uint16_t)ks_floor;
    pol.root_revoked_mask = (uint8_t)mask;
    pol.production = (production != 0);
    image_info_t info;
    uint8_t reason = 0xEEu;
    uint32_t rc = image_verify(buf, tsn_slot_base(slot), size, slot,
                               install ? VERIFY_AT_INSTALL : VERIFY_AT_BOOT, &pol, &info, &reason);
    if ((reason == RSN_OK) != (rc == FIH_SUCCESS)) {
        return 0xFE; /* hardened result disagrees with the reason: a bug */
    }
    (void)memcpy(digest, info.digest, 32u);
    return reason;
}
