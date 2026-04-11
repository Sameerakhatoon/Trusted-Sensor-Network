/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Header and TLV parser (SB-IMG-01 to SB-IMG-10). Every length is checked
 * against the bytes that remain before it is used, and nothing outside
 * [img, img + img_len) is ever read (SB-IMG-03). Fuzzed by FZ-01.
 */
#include <stddef.h>
#include <string.h>

#include "image.h"
#include "tsn_layout.h"

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static uint8_t check_header(const uint8_t *img, uint32_t img_len, uint32_t slot_base,
                            uint8_t slot_id, image_parsed_t *out)
{
    if (img_len < (IMG_HDR_SIZE + 8u)) {
        return RSN_SIZE;
    }
    if ((rd32(&img[0x00]) != IMG_MAGIC) || (rd16(&img[0x04]) != IMG_HDR_VERSION)) {
        return RSN_HDR_MAGIC;
    }
    out->payload_size = rd32(&img[0x08]);
    out->load_addr = rd32(&img[0x0C]);
    out->prot_tlv_size = rd16(&img[0x10]);
    out->image_type = img[0x12];
    out->slot_id = img[0x13];
    out->flags = rd32(&img[0x14]);

    if ((rd16(&img[0x06]) != IMG_HDR_SIZE) || ((out->flags & ~IMG_FLAG_DEV_SIGNED) != 0u) ||
        (rd32(&img[0x18]) != 0u) || (rd32(&img[0x1C]) != 0u)) {
        return RSN_HDR_FIELDS;
    }
    if ((out->image_type != IMG_TYPE_APP) && (out->image_type != IMG_TYPE_GOLDEN)) {
        return RSN_HDR_FIELDS;
    }
    for (uint32_t i = IMG_HDR_USED; i < IMG_HDR_SIZE; i++) {
        if (img[i] != 0xFFu) {
            return RSN_HDR_FIELDS; /* SB-IMG-10 */
        }
    }
    /* SB-IMG-07: linked for this slot, named for this slot, right type. */
    {
        uint8_t want_type = (slot_id == TSN_SLOT_GOLDEN) ? IMG_TYPE_GOLDEN : IMG_TYPE_APP;
        if ((out->load_addr != (slot_base + IMG_HDR_SIZE)) || (out->slot_id != slot_id) ||
            (out->image_type != want_type)) {
            return RSN_SLOT_MISMATCH;
        }
    }
    /* SB-IMG-09 */
    if ((out->payload_size == 0u) || ((out->payload_size & 3u) != 0u) ||
        (img_len < (IMG_HDR_SIZE + TSN_TLV_RESERVE)) ||
        (out->payload_size > (img_len - IMG_HDR_SIZE - TSN_TLV_RESERVE))) {
        return RSN_SIZE;
    }
    return RSN_OK;
}

/* Walk the protected area: exactly one SEMVER, SEC_COUNTER and HW_ID,
 * optional extras, unknown critical types rejected (SB-IMG-04, -06). */
static uint8_t parse_protected(const uint8_t *area, uint32_t total, image_parsed_t *out)
{
    uint32_t off = 4u;
    uint32_t seen = 0u;
    enum {
        SEEN_SEMVER = 1u,
        SEEN_CTR = 2u,
        SEEN_HWID = 4u,
        SEEN_BUILD = 8u,
        SEEN_MKS = 16u,
        SEEN_REV = 32u,
        SEEN_TD = 64u
    };

    while (off < total) {
        if ((total - off) < 4u) {
            return RSN_TLV_FORMAT;
        }
        uint16_t type = rd16(&area[off]);
        uint16_t len = rd16(&area[off + 2u]);
        uint32_t padded = ((uint32_t)len + 3u) & ~3u;
        off += 4u;
        if (padded > (total - off)) {
            return RSN_TLV_FORMAT;
        }
        const uint8_t *v = &area[off];
        for (uint32_t i = len; i < padded; i++) {
            if (v[i] != 0u) {
                return RSN_TLV_FORMAT;
            }
        }
        uint32_t bit = 0u;
        uint16_t want_len = 0u;
        switch (type) {
        case TLV_SEMVER:
            bit = SEEN_SEMVER;
            want_len = 8u;
            break;
        case TLV_SEC_COUNTER:
            bit = SEEN_CTR;
            want_len = 4u;
            break;
        case TLV_HW_ID:
            bit = SEEN_HWID;
            want_len = 8u;
            break;
        case TLV_BUILD_ID:
            bit = SEEN_BUILD;
            want_len = 20u;
            break;
        case TLV_MIN_KEY_SERIAL:
            bit = SEEN_MKS;
            want_len = 2u;
            break;
        case TLV_REVOKE_ROOTS:
            bit = SEEN_REV;
            want_len = 1u;
            break;
        case TLV_TRIAL_DEADLINE:
            bit = SEEN_TD;
            want_len = 2u;
            break;
        default:
            if ((type & TLV_CRITICAL_BIT) != 0u) {
                return RSN_TLV_CRITICAL;
            }
            bit = 0u; /* unknown, non-critical: ignored */
            break;
        }
        if (bit != 0u) {
            if (len != want_len) {
                return RSN_TLV_FORMAT;
            }
            if ((seen & bit) != 0u) {
                return RSN_TLV_MISSING; /* duplicated */
            }
            seen |= bit;
            switch (type) {
            case TLV_SEMVER:
                out->sv_major = v[0];
                out->sv_minor = v[1];
                out->sv_patch = rd16(&v[2]);
                out->sv_build = rd32(&v[4]);
                break;
            case TLV_SEC_COUNTER:
                out->sec_counter = rd32(v);
                break;
            case TLV_HW_ID:
                out->hw_board = rd16(&v[0]);
                out->hw_rev_min = rd16(&v[2]);
                out->hw_rev_max = rd16(&v[4]);
                out->hw_flash_kb = rd16(&v[6]);
                break;
            case TLV_BUILD_ID:
                out->has_build_id = true;
                out->build_id = v;
                break;
            case TLV_MIN_KEY_SERIAL:
                out->has_min_key_serial = true;
                out->min_key_serial = rd16(v);
                break;
            case TLV_REVOKE_ROOTS:
                out->has_revoke_roots = true;
                out->revoke_roots = v[0];
                break;
            case TLV_TRIAL_DEADLINE:
                out->has_trial_deadline = true;
                out->trial_deadline_s = rd16(v);
                break;
            default:
                break;
            }
        }
        off += padded;
    }
    if ((seen & (SEEN_SEMVER | SEEN_CTR | SEEN_HWID)) != (SEEN_SEMVER | SEEN_CTR | SEEN_HWID)) {
        return RSN_TLV_MISSING;
    }
    return RSN_OK;
}

/* The unprotected area is fixed: SHA256, KEY_CERT, ED25519_SIG, in order. */
static uint8_t parse_unprotected(const uint8_t *area, uint32_t total, image_parsed_t *out)
{
    static const uint16_t k_type[3] = {TLV_SHA256, TLV_KEY_CERT, TLV_ED25519_SIG};
    static const uint16_t k_len[3] = {32u, KCRT_SIZE, 64u};
    uint32_t off = 4u;
    uint32_t n = 0u;
    const uint8_t *vals[3] = {NULL, NULL, NULL};

    while (off < total) {
        if ((total - off) < 4u) {
            return RSN_TLV_FORMAT;
        }
        uint16_t type = rd16(&area[off]);
        uint16_t len = rd16(&area[off + 2u]);
        uint32_t padded = ((uint32_t)len + 3u) & ~3u;
        off += 4u;
        if (padded > (total - off)) {
            return RSN_TLV_FORMAT;
        }
        for (uint32_t i = len; i < padded; i++) {
            if (area[off + i] != 0u) {
                return RSN_TLV_FORMAT;
            }
        }
        if (n >= 3u) {
            return RSN_TLV_MISSING; /* an extra entry */
        }
        if ((type != k_type[0]) && (type != k_type[1]) && (type != k_type[2])) {
            if ((type & TLV_CRITICAL_BIT) != 0u) {
                return RSN_TLV_CRITICAL;
            }
            return RSN_TLV_FORMAT;
        }
        if (type != k_type[n]) {
            /* a known type out of place: a duplicate or the wrong order */
            for (uint32_t k = 0u; k < n; k++) {
                if (k_type[k] == type) {
                    return RSN_TLV_MISSING;
                }
            }
            return RSN_TLV_FORMAT;
        }
        if (len != k_len[n]) {
            return RSN_TLV_FORMAT;
        }
        vals[n] = &area[off];
        n++;
        off += padded;
    }
    if (n != 3u) {
        return RSN_TLV_MISSING;
    }
    if (total != UNPROT_TLV_TOTAL) {
        return RSN_TLV_FORMAT;
    }
    out->sha256 = vals[0];
    out->kcert = vals[1];
    out->sig = vals[2];
    return RSN_OK;
}

uint8_t image_parse(const uint8_t *img, uint32_t img_len, uint32_t slot_base, uint8_t slot_id,
                    image_parsed_t *out)
{
    uint8_t r;

    (void)memset(out, 0, sizeof(*out));
    r = check_header(img, img_len, slot_base, slot_id, out);
    if (r != RSN_OK) {
        return r;
    }
    out->prot_off = IMG_HDR_SIZE + out->payload_size;
    /* check_header guarantees prot_off + 1 KB <= img_len */
    {
        const uint8_t *prot = &img[out->prot_off];
        uint16_t magic = rd16(&prot[0]);
        uint16_t total = rd16(&prot[2]);
        if ((magic != TLV_PROT_MAGIC) || (total != out->prot_tlv_size) || (total < 4u) ||
            ((total & 3u) != 0u) || ((uint32_t)total > (TSN_TLV_RESERVE - UNPROT_TLV_TOTAL))) {
            return RSN_TLV_FORMAT;
        }
        r = parse_protected(prot, total, out);
        if (r != RSN_OK) {
            return r;
        }
        out->unprot_off = out->prot_off + total;
    }
    {
        /* prot total <= 1 KB - 224, so the unprotected header and its fixed
         * 224 bytes fit inside the 1 KB reserve. */
        const uint8_t *un = &img[out->unprot_off];
        uint16_t magic = rd16(&un[0]);
        uint16_t total = rd16(&un[2]);
        if ((magic != TLV_UNPROT_MAGIC) || (total < 4u) || ((total & 3u) != 0u) ||
            (total > UNPROT_TLV_TOTAL)) {
            return RSN_TLV_FORMAT;
        }
        r = parse_unprotected(un, total, out);
        if (r != RSN_OK) {
            return r;
        }
        out->end_off = out->unprot_off + total;
    }
    if (!out->has_trial_deadline) {
        out->trial_deadline_s = TRIAL_DEADLINE_DEFAULT;
    }
    return RSN_OK;
}
