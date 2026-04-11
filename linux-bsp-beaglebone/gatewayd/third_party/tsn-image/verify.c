/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Full image verification (SB-CRY-01), in this order:
 *   header -> TLV parse -> HW_ID -> security counter -> vector sanity ->
 *   SHA-256 recompute and compare -> certificate checks and signature ->
 *   image signature -> (install only) blank tail.
 * Cheap checks come first so a garbage slot costs microseconds, and the
 * expensive Ed25519 checks run only on a well-formed image.
 *
 * Hardening (s6.8.5): each passed check adds its constant to a control-
 * flow counter; success requires the exact expected sum and two separate
 * comparisons of the signature result, each after a random delay.
 */
#include <string.h>

#include "ed25519_port.h"
#include "image.h"
#include "sha256.h"
#include "tsn_layout.h"

#define HASH_STEP 4096u

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Constant-time 32-byte comparison returning a hardened value. */
static uint32_t ct_eq32(const uint8_t *a, const uint8_t *b)
{
    uint32_t diff = 0u;
    for (uint32_t i = 0u; i < 32u; i++) {
        diff |= (uint32_t)(a[i] ^ b[i]);
    }
    return (diff == 0u) ? FIH_SUCCESS : FIH_FAILURE;
}

static uint8_t check_vectors(const uint8_t *img, const image_parsed_t *p, image_info_t *out)
{
    uint32_t msp = rd32(&img[IMG_HDR_SIZE]);
    uint32_t rv = rd32(&img[IMG_HDR_SIZE + 4u]);
    uint32_t rv_addr = rv & ~1u;

    out->initial_msp = msp;
    out->reset_vector = rv;
    out->vtor = p->load_addr;
    /* SB-HO-01: MSP inside SRAM below the boot share, 8-byte aligned;
     * reset vector inside the payload with the Thumb bit set. */
    if ((msp <= TSN_SRAM_BASE) || (msp > TSN_BOOT_SHARE_BASE) || ((msp & 7u) != 0u)) {
        return RSN_VECTOR;
    }
    if (((rv & 1u) == 0u) || (rv_addr < p->load_addr) ||
        (rv_addr >= (p->load_addr + p->payload_size))) {
        return RSN_VECTOR;
    }
    return RSN_OK;
}

static void hash_image(const uint8_t *img, uint32_t len, const verify_policy_t *pol,
                       uint8_t out[32])
{
    sha256_ctx_t ctx;
    uint32_t off = 0u;
    sha256_init(&ctx);
    while (off < len) {
        uint32_t n = ((len - off) > HASH_STEP) ? HASH_STEP : (len - off);
        sha256_update(&ctx, &img[off], n);
        off += n;
        if (pol->kick != NULL) {
            pol->kick(); /* SB-WDG-01: between 4 KB steps */
        }
    }
    sha256_final(&ctx, out);
}

uint32_t image_verify(const uint8_t *img, uint32_t slot_base, uint32_t slot_size, uint8_t slot_id,
                     verify_ctx_t ctx, const verify_policy_t *pol, image_info_t *out,
                     uint8_t *reason)
{
    image_parsed_t p;
    keycert_t kc;
    uint8_t msg[8u + 32u];
    uint32_t cf = 0u;
    uint32_t sig_rc = FIH_FAILURE;
    fih_int rc = FIH_FAILURE;
    uint8_t r = RSN_OK;

    (void)memset(out, 0, sizeof(*out));

    r = image_parse(img, slot_size, slot_base, slot_id, &p);
    if (r != RSN_OK) {
        goto done;
    }
    cf += FIH_CF_HEADER;
    cf += FIH_CF_TLV;

    r = hwid_check(&p, pol);
    if (r != RSN_OK) {
        goto done;
    }
    cf += FIH_CF_HWID;

    {
        uint32_t floor = (p.image_type == IMG_TYPE_GOLDEN) ? pol->golden_floor : pol->app_floor;
        if (p.sec_counter < floor) {
            r = RSN_COUNTER_LOW; /* SB-CTR-02; equal is accepted (SB-CTR-03) */
            goto done;
        }
    }
    cf += FIH_CF_COUNTER;

    r = check_vectors(img, &p, out);
    if (r != RSN_OK) {
        goto done;
    }
    cf += FIH_CF_VECTOR;

    /* SB-IMG-05: the digest covers slot base to the end of the protected
     * TLVs, header fill and payload padding included. */
    hash_image(img, p.unprot_off, pol, out->digest);
    if (ct_eq32(out->digest, p.sha256) != FIH_SUCCESS) {
        r = RSN_HASH;
        goto done;
    }
    if (fih_eq_success(ct_eq32(p.sha256, out->digest)) != FIH_SUCCESS) {
        r = RSN_HASH;
        goto done;
    }
    cf += FIH_CF_HASH;

    r = keycert_parse(p.kcert, &kc);
    if (r != RSN_OK) {
        goto done;
    }
    if ((((p.flags & IMG_FLAG_DEV_SIGNED) != 0u) ? 1u : 0u) !=
        (((kc.flags & KCRT_FLAG_DEV) != 0u) ? 1u : 0u)) {
        r = RSN_CERT_FORMAT; /* header DEV_SIGNED must agree */
        goto done;
    }
    if (p.has_revoke_roots) {
        /* SB-KEY-07: only roots below the signing chain's root. */
        uint8_t allowed = (uint8_t)((1u << kc.root_index) - 1u);
        if ((p.revoke_roots & (uint8_t)~allowed) != 0u) {
            r = RSN_TLV_FORMAT;
            goto done;
        }
    }
    cf += FIH_CF_CERT;

    r = keycert_check(&kc, (p.image_type == IMG_TYPE_GOLDEN) ? KCRT_USAGE_GOLDEN : KCRT_USAGE_APP,
                      pol);
    if (r != RSN_OK) {
        goto done;
    }
    cf += FIH_CF_CERTSIG;

    (void)memcpy(msg, CTX_IMG, 8u);
    (void)memcpy(&msg[8], out->digest, 32u);
    sig_rc = ed25519_verify(p.sig, kc.public_key, msg, sizeof(msg));
    if (fih_eq_success(sig_rc) != FIH_SUCCESS) {
        r = RSN_IMG_SIG;
        goto done;
    }
    cf += FIH_CF_IMGSIG;

    if (ctx == VERIFY_AT_INSTALL) {
        /* SB-IMG-11: nothing hidden after the signed area. */
        for (uint32_t i = p.end_off; i < slot_size; i++) {
            if (img[i] != 0xFFu) {
                r = RSN_TAIL;
                goto done;
            }
        }
        cf += FIH_CF_TAIL;
    }

    out->version = image_pack_version(p.sv_major, p.sv_minor, p.sv_patch);
    out->sec_counter = p.sec_counter;
    out->key_serial = kc.key_serial;
    out->root_index = kc.root_index;
    out->image_type = p.image_type;
    out->trial_deadline_s = p.trial_deadline_s;
    out->min_key_serial = p.has_min_key_serial ? p.min_key_serial : 0u;
    out->revoke_roots = p.has_revoke_roots ? p.revoke_roots : 0u;
    out->payload_size = p.payload_size;
    sha256(p.kcert, KCRT_SIZE, out->cert_digest);

    /* Final decision: exact control-flow sum and the signature result,
     * each compared on its own. */
    {
        uint32_t expected = (ctx == VERIFY_AT_INSTALL) ? FIH_CF_INSTALL_EXPECTED
                                                       : FIH_CF_BOOT_EXPECTED;
        if (cf == expected) {
            rc = sig_rc;
        }
        if (cf != expected) {
            rc = FIH_FAILURE;
            r = RSN_IMG_SIG;
        }
    }

done:
    out->cf_count = cf;
    if (r != RSN_OK) {
        rc = FIH_FAILURE;
    }
    *reason = r;
    return rc;
}
