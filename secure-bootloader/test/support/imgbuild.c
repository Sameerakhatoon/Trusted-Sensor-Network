/* SPDX-License-Identifier: Apache-2.0 */
#include "imgbuild.h"

#include <string.h>

#include "monocypher-ed25519.h"
#include "sha256.h"
#include "tsn_layout.h"

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void seed_for(const char *tag, uint8_t i, uint8_t seed[32])
{
    uint8_t buf[32];
    size_t n = strlen(tag);
    (void)memcpy(buf, tag, n);
    buf[n] = i;
    sha256(buf, n + 1u, seed);
}

static void keypair(const char *tag, uint8_t i, uint8_t sk[64], uint8_t pk[32])
{
    uint8_t seed[32];
    seed_for(tag, i, seed);
    crypto_ed25519_key_pair(sk, pk, seed);
}

void imgb_test_roots(uint8_t roots[TSN_ROOT_COUNT][32])
{
    uint8_t sk[64];
    for (uint8_t i = 0u; i < TSN_ROOT_COUNT; i++) {
        keypair("unit-test-root", i, sk, roots[i]);
    }
}

void imgb_key_pub(uint8_t k, uint8_t pub[32])
{
    uint8_t sk[64];
    keypair("unit-test-image-key", k, sk, pub);
}

void imgb_sign_with_key(uint8_t k, const uint8_t *msg, uint32_t len, uint8_t sig[64])
{
    uint8_t sk[64];
    uint8_t pk[32];
    keypair("unit-test-image-key", k, sk, pk);
    crypto_ed25519_sign(sig, sk, msg, len);
}

void imgb_policy(verify_policy_t *pol, const uint8_t (*roots)[32])
{
    (void)memset(pol, 0, sizeof(*pol));
    pol->roots = roots;
    pol->board_id = TSN_BOARD_ID;
    pol->board_rev = 1u;
    pol->flash_kb = 1024u;
}

void imgb_defaults(imgb_params_t *p, uint8_t slot)
{
    (void)memset(p, 0, sizeof(*p));
    p->slot = slot;
    p->image_type = (slot == TSN_SLOT_GOLDEN) ? IMG_TYPE_GOLDEN : IMG_TYPE_APP;
    p->payload_size = 4096u;
    p->payload_seed = 1u;
    p->sv_major = 1u;
    p->sv_minor = 2u;
    p->sv_patch = 3u;
    p->sv_build = 27u;
    p->sec_counter = 5u;
    p->hw_board = TSN_BOARD_ID;
    p->hw_rev_min = 1u;
    p->hw_rev_max = 255u;
    p->hw_flash_kb = 1024u;
    p->min_key_serial = -1;
    p->revoke_roots = -1;
    p->trial_deadline = -1;
    p->build_id = true;
    p->root_index = 0u;
    p->cert_signer_key = -1;
    p->key_index = 0u;
    p->key_usage = KCRT_USAGE_APP | KCRT_USAGE_GOLDEN;
    p->cert_flags = 0u;
    p->key_serial = 1u;
    p->cert_board = TSN_BOARD_ID;
    p->hdr_flags = 0u;
    p->msp = 0x2001F800u;
    p->reset_off = 0x101u & ~1u;
}

void imgb_make_cert(uint8_t k, uint8_t r, uint8_t usage, uint8_t flags, uint16_t serial,
                    uint8_t out[KCRT_SIZE])
{
    uint8_t sk[64];
    uint8_t pk[32];
    uint8_t msg[7 + KCRT_SIGNED_LEN];
    (void)memset(out, 0, KCRT_SIZE);
    wr32(&out[0x00], KCRT_MAGIC);
    out[0x04] = KCRT_VERSION;
    out[0x05] = r;
    out[0x06] = usage;
    out[0x07] = flags;
    wr16(&out[0x08], serial);
    wr16(&out[0x0A], TSN_BOARD_ID);
    imgb_key_pub(k, &out[0x10]);
    keypair("unit-test-root", r, sk, pk);
    (void)memcpy(msg, CTX_KC, 7u);
    (void)memcpy(&msg[7], out, KCRT_SIGNED_LEN);
    crypto_ed25519_sign(&out[0x30], sk, msg, sizeof(msg));
}

static uint32_t put_tlv(uint8_t *area, uint32_t off, uint16_t type, const uint8_t *v, uint16_t len)
{
    wr16(&area[off], type);
    wr16(&area[off + 2u], len);
    if (len > 0u) {
        (void)memcpy(&area[off + 4u], v, len);
    }
    uint32_t padded = ((uint32_t)len + 3u) & ~3u;
    for (uint32_t i = len; i < padded; i++) {
        area[off + 4u + i] = 0u;
    }
    return off + 4u + padded;
}

static void sign_cert(const imgb_params_t *p, uint8_t *cert)
{
    uint8_t sk[64];
    uint8_t pk[32];
    uint8_t msg[7 + KCRT_SIGNED_LEN];
    if (p->cert_signer_key < 0) {
        keypair("unit-test-root", p->root_index, sk, pk);
    } else {
        keypair("unit-test-image-key", (uint8_t)p->cert_signer_key, sk, pk);
    }
    (void)memcpy(msg, CTX_KC, 7u);
    (void)memcpy(&msg[7], cert, KCRT_SIGNED_LEN);
    crypto_ed25519_sign(&cert[0x30], sk, msg, sizeof(msg));
}

void imgb_resign(const imgb_params_t *p, uint8_t *img, uint32_t slot_size)
{
    uint8_t digest[32];
    uint8_t msg[40];
    uint8_t sk[64];
    uint8_t pk[32];
    (void)slot_size;
    uint32_t payload = rd32(&img[0x08]);
    uint32_t prot_off = 0x200u + payload;
    uint32_t prot_total = rd16(&img[prot_off + 2u]);
    uint32_t un = prot_off + prot_total;
    sha256(img, un, digest);
    (void)memcpy(&img[un + 4u + 4u], digest, 32u);
    keypair("unit-test-image-key", p->key_index, sk, pk);
    (void)memcpy(msg, CTX_IMG, 8u);
    (void)memcpy(&msg[8], digest, 32u);
    crypto_ed25519_sign(&img[un + 4u + 36u + 116u + 4u], sk, msg, sizeof(msg));
}

uint32_t imgb_build(const imgb_params_t *p, uint8_t *img, uint32_t slot_size)
{
    uint32_t base = tsn_slot_base(p->slot);
    uint32_t load = base + 0x200u;
    uint8_t v[32];
    (void)slot_size;

    /* header */
    wr32(&img[0x00], IMG_MAGIC);
    wr16(&img[0x04], IMG_HDR_VERSION);
    wr16(&img[0x06], IMG_HDR_SIZE);
    wr32(&img[0x08], p->payload_size);
    wr32(&img[0x0C], load);
    img[0x12] = p->image_type;
    img[0x13] = p->slot;
    wr32(&img[0x14], p->hdr_flags);
    wr32(&img[0x18], 0u);
    wr32(&img[0x1C], 0u);
    (void)memset(&img[0x20], 0xFF, 0x200u - 0x20u);

    /* payload: vector table, then pseudo-random code bytes */
    {
        uint32_t s = p->payload_seed * 747796405u + 1u;
        for (uint32_t i = 8u; i < p->payload_size; i++) {
            s = s * 1664525u + 1013904223u;
            img[0x200u + i] = (uint8_t)(s >> 24);
        }
        wr32(&img[0x200u], p->msp);
        wr32(&img[0x204u], (load + p->reset_off) | 1u);
    }

    /* protected TLVs */
    uint32_t prot_off = 0x200u + p->payload_size;
    uint8_t *prot = &img[prot_off];
    uint32_t o = 4u;
    v[0] = p->sv_major;
    v[1] = p->sv_minor;
    wr16(&v[2], p->sv_patch);
    wr32(&v[4], p->sv_build);
    o = put_tlv(prot, o, TLV_SEMVER, v, 8u);
    wr32(v, p->sec_counter);
    o = put_tlv(prot, o, TLV_SEC_COUNTER, v, 4u);
    wr16(&v[0], p->hw_board);
    wr16(&v[2], p->hw_rev_min);
    wr16(&v[4], p->hw_rev_max);
    wr16(&v[6], p->hw_flash_kb);
    o = put_tlv(prot, o, TLV_HW_ID, v, 8u);
    if (p->build_id) {
        for (uint8_t i = 0u; i < 20u; i++) {
            v[i] = (uint8_t)(0xB0u + i);
        }
        o = put_tlv(prot, o, TLV_BUILD_ID, v, 20u);
    }
    if (p->min_key_serial >= 0) {
        wr16(v, (uint16_t)p->min_key_serial);
        o = put_tlv(prot, o, TLV_MIN_KEY_SERIAL, v, 2u);
    }
    if (p->revoke_roots >= 0) {
        v[0] = (uint8_t)p->revoke_roots;
        o = put_tlv(prot, o, TLV_REVOKE_ROOTS, v, 1u);
    }
    if (p->trial_deadline >= 0) {
        wr16(v, (uint16_t)p->trial_deadline);
        o = put_tlv(prot, o, TLV_TRIAL_DEADLINE, v, 2u);
    }
    if (p->extra_tlv_type != 0u) {
        (void)memset(v, 0x5A, sizeof(v));
        o = put_tlv(prot, o, p->extra_tlv_type, v, p->extra_tlv_len);
    }
    wr16(&prot[0], TLV_PROT_MAGIC);
    wr16(&prot[2], (uint16_t)o);
    wr16(&img[0x10], (uint16_t)o);

    /* unprotected TLVs: SHA256, KEY_CERT, ED25519_SIG */
    uint32_t un_off = prot_off + o;
    uint8_t *un = &img[un_off];
    uint8_t cert[KCRT_SIZE];
    uint8_t zero64[64];
    (void)memset(cert, 0, sizeof(cert));
    (void)memset(zero64, 0, sizeof(zero64));
    wr32(&cert[0x00], KCRT_MAGIC);
    cert[0x04] = KCRT_VERSION;
    cert[0x05] = p->root_index;
    cert[0x06] = p->key_usage;
    cert[0x07] = p->cert_flags;
    wr16(&cert[0x08], p->key_serial);
    wr16(&cert[0x0A], p->cert_board);
    imgb_key_pub(p->key_index, &cert[0x10]);
    sign_cert(p, cert);
    uint32_t u = 4u;
    u = put_tlv(un, u, TLV_SHA256, zero64, 32u);
    u = put_tlv(un, u, TLV_KEY_CERT, cert, KCRT_SIZE);
    u = put_tlv(un, u, TLV_ED25519_SIG, zero64, 64u);
    wr16(&un[0], TLV_UNPROT_MAGIC);
    wr16(&un[2], (uint16_t)u);
    imgb_resign(p, img, slot_size);
    return un_off + u;
}
