/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-03 header rules, every field valid and invalid (SB-IMG-01, -02, -09, -10, SB-CTR-01)
 * UT-04 TLV parser malformed-case table (SB-IMG-03, -04, -06)
 * UT-07 chain verification: every reason code of s6.8.4 reachable from a
 *       crafted image (SB-CRY-01, -04, -06, SB-IMG-05, -07, -08, -11, SB-KEY-01..04)
 * UT-08 revocation rules: key serial floor, root revocation order, R0
 *       trying to revoke R1 (SB-KEY-05, -06, -07)
 * UT-16 counter floor: equal accepted, lower refused (SB-CTR-02, -03)
 * UT-42 FIH: control-flow counter, double compare under an injected skip (SB-CRY-07)
 */
#include <string.h>

#include "fih.h"
#include "image.h"
#include "imgbuild.h"
#include "test_util.h"
#include "tsn_layout.h"
#include "unity.h"

static uint8_t slot[TSN_SLOT_AB_SIZE];
static uint8_t roots[TSN_ROOT_COUNT][32];
static verify_policy_t pol;
static imgb_params_t prm;
static image_info_t info;
static uint32_t img_len;

void setUp(void)
{
    imgb_test_roots(roots);
    imgb_policy(&pol, (const uint8_t(*)[32])roots);
    imgb_defaults(&prm, TSN_SLOT_A);
    (void)memset(slot, 0xFF, sizeof(slot));
}

void tearDown(void) {}

static void build(void)
{
    (void)memset(slot, 0xFF, sizeof(slot));
    img_len = imgb_build(&prm, slot, sizeof(slot));
}

static uint8_t verify_slot(uint8_t slot_id, verify_ctx_t ctx)
{
    uint8_t reason = 0xEEu;
    uint32_t size = tsn_slot_size(slot_id);
    fih_int rc = image_verify(slot, tsn_slot_base(slot_id), size, slot_id, ctx, &pol, &info,
                              &reason);
    if (reason == RSN_OK) {
        TEST_ASSERT_EQUAL_HEX32(FIH_SUCCESS, rc);
    } else {
        TEST_ASSERT_EQUAL_HEX32(FIH_FAILURE, rc);
    }
    return reason;
}

static uint8_t verify_a(void)
{
    return verify_slot(TSN_SLOT_A, VERIFY_AT_INSTALL);
}

static void wr32(uint32_t off, uint32_t v)
{
    slot[off] = (uint8_t)v;
    slot[off + 1u] = (uint8_t)(v >> 8);
    slot[off + 2u] = (uint8_t)(v >> 16);
    slot[off + 3u] = (uint8_t)(v >> 24);
}

static void test_valid_image_verifies(void)
{
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a());
    TEST_ASSERT_EQUAL_HEX32(0x01020003u, info.version);
    TEST_ASSERT_EQUAL_UINT32(5u, info.sec_counter);
    TEST_ASSERT_EQUAL_UINT32(FIH_CF_INSTALL_EXPECTED, info.cf_count);
    TEST_ASSERT_EQUAL_UINT16(120u, info.trial_deadline_s);
    TEST_ASSERT_EQUAL_HEX32(TSN_SLOT_A_BASE + 0x200u, info.vtor);
    TEST_ASSERT_EQUAL_HEX32(FIH_SUCCESS,
                            image_verify(slot, TSN_SLOT_A_BASE, TSN_SLOT_AB_SIZE, 0u,
                                         VERIFY_AT_BOOT, &pol, &info, &(uint8_t){0}));
    TEST_ASSERT_EQUAL_UINT32(FIH_CF_BOOT_EXPECTED, info.cf_count);
    /* The same build for B and golden verifies in its own slot. */
    imgb_defaults(&prm, TSN_SLOT_B);
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_slot(TSN_SLOT_B, VERIFY_AT_INSTALL));
    imgb_defaults(&prm, TSN_SLOT_GOLDEN);
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_slot(TSN_SLOT_GOLDEN, VERIFY_AT_INSTALL));
}

static void test_ut03_header_rules(void)
{
    build();
    struct {
        uint32_t off;
        uint32_t val;
        uint8_t reason;
    } cases[] = {
        {0x00u, 0x314E5355u, RSN_HDR_MAGIC},
        {0x04u, 0x02000002u, RSN_HDR_MAGIC},     /* hdr_version 2 */
        {0x04u, 0x01000001u, RSN_HDR_FIELDS},    /* hdr_size 0x100 */
        {0x14u, 0x00000002u, RSN_HDR_FIELDS},    /* undefined flag bit */
        {0x18u, 0x00000001u, RSN_HDR_FIELDS},    /* reserved0 */
        {0x1Cu, 0x80000000u, RSN_HDR_FIELDS},    /* reserved1 */
        {0x40u, 0xFFFF00FFu, RSN_HDR_FIELDS},    /* fill not 0xFF */
        {0x1FCu, 0x7FFFFFFFu, RSN_HDR_FIELDS},   /* last fill byte */
        {0x0Cu, 0x08080200u, RSN_SLOT_MISMATCH}, /* load_addr of B */
        {0x08u, 0x00001002u, RSN_SIZE},          /* not a multiple of 4 */
        {0x08u, 0x00000000u, RSN_SIZE},          /* zero */
        {0x08u, 0x0005FA04u, RSN_SIZE},          /* one word over the limit */
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        build();
        wr32(cases[i].off, cases[i].val);
        char m[48];
        (void)snprintf(m, sizeof(m), "case %u", (unsigned)i);
        TEST_ASSERT_EQUAL_HEX8_MESSAGE(cases[i].reason, verify_a(), m);
    }
    /* slot_id and image_type */
    build();
    slot[0x13] = 1u;
    TEST_ASSERT_EQUAL_HEX8(RSN_SLOT_MISMATCH, verify_a());
    build();
    slot[0x12] = IMG_TYPE_GOLDEN;
    TEST_ASSERT_EQUAL_HEX8(RSN_SLOT_MISMATCH, verify_a());
    build();
    slot[0x12] = 0x07u;
    TEST_ASSERT_EQUAL_HEX8(RSN_HDR_FIELDS, verify_a());
    /* The largest legal payload still parses. */
    imgb_defaults(&prm, TSN_SLOT_A);
    prm.payload_size = TSN_SLOT_AB_SIZE - 0x200u - 0x400u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a());
}

/* Parse-only checks on the TLV areas (no signature needed). */
static uint8_t parse_a(void)
{
    image_parsed_t p;
    return image_parse(slot, TSN_SLOT_AB_SIZE, TSN_SLOT_A_BASE, 0u, &p);
}

static void test_ut04_tlv_table(void)
{
    image_parsed_t p;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, image_parse(slot, TSN_SLOT_AB_SIZE, TSN_SLOT_A_BASE, 0u, &p));
    uint32_t prot = p.prot_off;
    uint32_t un = p.unprot_off;
    TEST_ASSERT_EQUAL_UINT32(4u + 12u + 8u + 12u + 24u, un - prot); /* 60 bytes, as s6.7.2 */
    TEST_ASSERT_EQUAL_UINT32(224u, p.end_off - un);

    /* protected area magic, total mismatch with header, oversize */
    build();
    slot[prot] ^= 1u;
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_FORMAT, parse_a());
    build();
    slot[0x10] = (uint8_t)(slot[0x10] + 4u);
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_FORMAT, parse_a());
    /* an entry whose length runs past the area */
    build();
    slot[prot + 4u + 2u] = 0x40u; /* SEMVER len 64 */
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_FORMAT, parse_a());
    /* SEMVER with the wrong (but in-bounds) length */
    build();
    slot[prot + 4u + 2u] = 4u;
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_FORMAT, parse_a());
    /* non-zero padding byte after HW_ID? HW_ID has no padding; use BUILD_ID's
     * 20 bytes (no pad) -> put an odd-length unknown TLV instead below. */
    imgb_defaults(&prm, TSN_SLOT_A);
    prm.extra_tlv_type = 0x0150u;
    prm.extra_tlv_len = 3u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, parse_a()); /* unknown non-critical ignored */
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a());
    image_parse(slot, TSN_SLOT_AB_SIZE, TSN_SLOT_A_BASE, 0u, &p);
    slot[p.unprot_off - 1u] = 0x01u; /* its padding byte */
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_FORMAT, parse_a());
    /* zero-length unknown entry is fine; unknown critical is not */
    prm.extra_tlv_len = 0u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, parse_a());
    prm.extra_tlv_type = 0x8150u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_CRITICAL, parse_a());
    /* duplicate SEC_COUNTER: rewrite BUILD_ID's header into a second SEC_COUNTER
     * sized entry is awkward; instead duplicate via the extra entry */
    prm.extra_tlv_type = TLV_SEC_COUNTER;
    prm.extra_tlv_len = 4u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_MISSING, parse_a());
    /* missing HW_ID: retype it to an unknown non-critical type */
    imgb_defaults(&prm, TSN_SLOT_A);
    build();
    slot[prot + 4u + 12u + 8u] = 0x99u;
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_MISSING, parse_a());
    /* unprotected area: wrong magic, wrong order, missing entry, extra */
    build();
    slot[un] ^= 1u;
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_FORMAT, parse_a());
    build();
    slot[un + 4u] = 0x02u; /* SHA256 retyped as KEY_CERT: out of order */
    slot[un + 5u] = 0x02u;
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_FORMAT, parse_a());
    build();
    slot[un + 2u] = (uint8_t)(224u - 68u); /* total without the signature */
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_MISSING, parse_a());
    build();
    slot[un + 4u + 36u] = 0x01u; /* KEY_CERT retyped as SHA256: duplicate */
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_MISSING, parse_a());
    build();
    slot[un + 4u + 36u + 1u] = 0x81u; /* unknown critical in unprotected */
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_CRITICAL, parse_a());
    build();
    slot[un + 4u + 2u] = 31u; /* SHA256 len 31 */
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_FORMAT, parse_a());
    /* a tiny slot buffer never reads out of bounds */
    TEST_ASSERT_EQUAL_HEX8(RSN_SIZE, image_parse(slot, 0x300u, TSN_SLOT_A_BASE, 0u, &p));
}

static void test_ut07_every_reason_code(void)
{
    /* HW_ID: board, revision range, flash size, certificate board */
    prm.hw_board = 0x4072u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_HW_ID, verify_a());
    imgb_defaults(&prm, 0u);
    prm.hw_rev_min = 2u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_HW_ID, verify_a());
    imgb_defaults(&prm, 0u);
    prm.hw_flash_kb = 512u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_HW_ID, verify_a());
    imgb_defaults(&prm, 0u);
    prm.cert_board = 0x1234u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_HW_ID, verify_a());
    prm.cert_board = KCRT_BOARD_ANY;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a());

    /* VECTOR: MSP outside SRAM, inside the boot share, misaligned; reset
     * vector outside the payload */
    uint32_t bad_msp[] = {0x20000000u, 0x2001F808u, 0x2001F7FCu, 0x10010008u, 0x10000000u};
    for (size_t i = 0u; i < 5u; i++) {
        imgb_defaults(&prm, 0u);
        prm.msp = bad_msp[i];
        build();
        TEST_ASSERT_EQUAL_HEX8(RSN_VECTOR, verify_a());
    }
    /* CCM top is a valid MSP (repo 1 and repo 3 put the main stack there). */
    imgb_defaults(&prm, 0u);
    prm.msp = 0x10010000u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a());
    imgb_defaults(&prm, 0u);
    prm.reset_off = prm.payload_size;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_VECTOR, verify_a());
    build();
    wr32(0x204u, TSN_SLOT_A_BASE + 0x300u); /* Thumb bit clear */
    imgb_resign(&prm, slot, sizeof(slot));
    TEST_ASSERT_EQUAL_HEX8(RSN_VECTOR, verify_a());

    /* HASH: one payload bit flipped after signing */
    imgb_defaults(&prm, 0u);
    build();
    slot[0x800] ^= 0x10u;
    TEST_ASSERT_EQUAL_HEX8(RSN_HASH, verify_a());
    /* HASH: TLV value tampered */
    build();
    image_parsed_t p;
    image_parse(slot, TSN_SLOT_AB_SIZE, TSN_SLOT_A_BASE, 0u, &p);
    slot[p.unprot_off + 8u] ^= 1u;
    TEST_ASSERT_EQUAL_HEX8(RSN_HASH, verify_a());

    /* CERT_FORMAT: root index 3, unknown usage bit, unknown flag, serial 0,
     * DEV flag disagreeing with the header */
    imgb_defaults(&prm, 0u);
    prm.root_index = 3u;
    prm.cert_signer_key = 0;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_CERT_FORMAT, verify_a());
    imgb_defaults(&prm, 0u);
    prm.key_usage = 0x09u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_CERT_FORMAT, verify_a());
    imgb_defaults(&prm, 0u);
    prm.cert_flags = 0x02u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_CERT_FORMAT, verify_a());
    imgb_defaults(&prm, 0u);
    prm.key_serial = 0u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_CERT_FORMAT, verify_a());
    imgb_defaults(&prm, 0u);
    prm.cert_flags = KCRT_FLAG_DEV;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_CERT_FORMAT, verify_a());
    prm.hdr_flags = IMG_FLAG_DEV_SIGNED;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a()); /* dev profile accepts DEV */

    /* DEV_KEY in production (SB-KEY-03, FI-13) */
    pol.production = true;
    TEST_ASSERT_EQUAL_HEX8(RSN_DEV_KEY, verify_a());
    pol.production = false;

    /* ROOT_REVOKED */
    imgb_defaults(&prm, 0u);
    build();
    pol.root_revoked_mask = 0x01u;
    TEST_ASSERT_EQUAL_HEX8(RSN_ROOT_REVOKED, verify_a());
    pol.root_revoked_mask = 0u;

    /* KEY_USAGE: APP-only key on the golden image, GOLDEN-only on an app */
    imgb_defaults(&prm, TSN_SLOT_GOLDEN);
    prm.key_usage = KCRT_USAGE_APP;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_KEY_USAGE, verify_slot(TSN_SLOT_GOLDEN, VERIFY_AT_INSTALL));
    imgb_defaults(&prm, 0u);
    prm.key_usage = KCRT_USAGE_GOLDEN | KCRT_USAGE_DIAG;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_KEY_USAGE, verify_a());

    /* KEY_REVOKED */
    imgb_defaults(&prm, 0u);
    prm.key_serial = 2u;
    build();
    pol.key_serial_floor = 3u;
    TEST_ASSERT_EQUAL_HEX8(RSN_KEY_REVOKED, verify_a());
    pol.key_serial_floor = 2u;
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a());
    pol.key_serial_floor = 0u;

    /* CERT_SIG: certificate signed by an image key, not a root (FI-07) */
    imgb_defaults(&prm, 0u);
    prm.cert_signer_key = 2;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_CERT_SIG, verify_a());
    /* CERT_SIG: valid cert under root 0 relabelled as root 1 */
    imgb_defaults(&prm, 0u);
    build();
    image_parse(slot, TSN_SLOT_AB_SIZE, TSN_SLOT_A_BASE, 0u, &p);
    slot[p.unprot_off + 40u + 4u + 5u] = 1u;
    TEST_ASSERT_EQUAL_HEX8(RSN_CERT_SIG, verify_a());

    /* IMG_SIG: signature byte flipped; image signed by a different key */
    imgb_defaults(&prm, 0u);
    build();
    image_parse(slot, TSN_SLOT_AB_SIZE, TSN_SLOT_A_BASE, 0u, &p);
    slot[p.end_off - 1u] ^= 0x80u;
    TEST_ASSERT_EQUAL_HEX8(RSN_IMG_SIG, verify_a());
    build();
    {
        imgb_params_t other = prm;
        other.key_index = 1u; /* resign with key 1, cert still certifies key 0 */
        imgb_resign(&other, slot, sizeof(slot));
    }
    TEST_ASSERT_EQUAL_HEX8(RSN_IMG_SIG, verify_a());

    /* TAIL: garbage after the TLVs is refused at install, not at boot (FI-12) */
    imgb_defaults(&prm, 0u);
    build();
    slot[TSN_SLOT_AB_SIZE - 1u] = 0x00u;
    TEST_ASSERT_EQUAL_HEX8(RSN_TAIL, verify_slot(0u, VERIFY_AT_INSTALL));
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_slot(0u, VERIFY_AT_BOOT));

    /* SLOT_MISMATCH: an A build verified as B (FI-09, EM-04) */
    imgb_defaults(&prm, TSN_SLOT_A);
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_SLOT_MISMATCH, verify_slot(TSN_SLOT_B, VERIFY_AT_INSTALL));

    /* A wrong root key table refuses everything (SB-KEY-01). */
    uint8_t other_roots[3][32];
    (void)memset(other_roots, 0x11, sizeof(other_roots));
    pol.roots = (const uint8_t(*)[32])other_roots;
    TEST_ASSERT_EQUAL_HEX8(RSN_CERT_SIG, verify_a());
}

static void test_ut16_counter_floor(void)
{
    prm.sec_counter = 7u;
    build();
    pol.app_floor = 7u;
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a()); /* equal accepted (SB-CTR-03) */
    pol.app_floor = 8u;
    TEST_ASSERT_EQUAL_HEX8(RSN_COUNTER_LOW, verify_a());
    /* The golden image uses its own counter domain. */
    imgb_defaults(&prm, TSN_SLOT_GOLDEN);
    prm.sec_counter = 1u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_slot(TSN_SLOT_GOLDEN, VERIFY_AT_BOOT));
    pol.golden_floor = 2u;
    TEST_ASSERT_EQUAL_HEX8(RSN_COUNTER_LOW, verify_slot(TSN_SLOT_GOLDEN, VERIFY_AT_BOOT));
}

static void test_ut08_revocation_rules(void)
{
    /* R1-signed release revoking R0: allowed, reported to the caller. */
    prm.root_index = 1u;
    prm.revoke_roots = 0x01;
    prm.min_key_serial = 4;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a());
    TEST_ASSERT_EQUAL_HEX8(0x01u, info.revoke_roots);
    TEST_ASSERT_EQUAL_UINT16(4u, info.min_key_serial);
    TEST_ASSERT_EQUAL_UINT8(1u, info.root_index);
    /* R0-signed release trying to revoke R1: refused. */
    imgb_defaults(&prm, 0u);
    prm.root_index = 0u;
    prm.revoke_roots = 0x02;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_FORMAT, verify_a());
    /* R2 may revoke R0 and R1 together, never itself. */
    imgb_defaults(&prm, 0u);
    prm.root_index = 2u;
    prm.revoke_roots = 0x03;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a());
    prm.revoke_roots = 0x04;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_TLV_FORMAT, verify_a());
    /* After R0 is revoked, R0 chains fail but R1 chains pass. */
    pol.root_revoked_mask = 0x01u;
    imgb_defaults(&prm, 0u);
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_ROOT_REVOKED, verify_a());
    prm.root_index = 1u;
    build();
    TEST_ASSERT_EQUAL_HEX8(RSN_OK, verify_a());
}

static void test_ut42_fih(void)
{
    /* Values are never 0/1 and far apart. */
    TEST_ASSERT_EQUAL_UINT32(32u, (uint32_t)__builtin_popcount(FIH_SUCCESS ^ FIH_FAILURE));
    TEST_ASSERT_EQUAL_HEX32(FIH_SUCCESS, fih_eq_success(FIH_SUCCESS));
    TEST_ASSERT_EQUAL_HEX32(FIH_FAILURE, fih_eq_success(FIH_FAILURE));
    TEST_ASSERT_EQUAL_HEX32(FIH_FAILURE, fih_eq_success(0u));
    TEST_ASSERT_EQUAL_HEX32(FIH_FAILURE, fih_eq_success(1u));
    /* A glitch that skips the first comparison is caught by the second. */
    fih_test_skip_first = 1u;
    TEST_ASSERT_EQUAL_HEX32(FIH_FAILURE, fih_eq_success(FIH_FAILURE));
    /* ... and a bad signature with the skip still fails verification. */
    build();
    image_parsed_t p;
    image_parse(slot, TSN_SLOT_AB_SIZE, TSN_SLOT_A_BASE, 0u, &p);
    slot[p.end_off - 3u] ^= 0x01u;
    fih_test_skip_first = 2u; /* call 1 is the hash check, call 2 the signature */
    TEST_ASSERT_EQUAL_HEX8(RSN_IMG_SIG, verify_a());
    TEST_ASSERT_EQUAL_UINT32(0u, fih_test_skip_first);
    /* The control-flow sum: dropping or repeating any one step breaks it. */
    const uint32_t steps[] = {FIH_CF_HEADER, FIH_CF_TLV,    FIH_CF_HWID,
                              FIH_CF_COUNTER, FIH_CF_VECTOR, FIH_CF_HASH,
                              FIH_CF_CERT,   FIH_CF_CERTSIG, FIH_CF_IMGSIG};
    for (size_t i = 0u; i < 9u; i++) {
        TEST_ASSERT_NOT_EQUAL(FIH_CF_BOOT_EXPECTED, FIH_CF_BOOT_EXPECTED - steps[i]);
        TEST_ASSERT_NOT_EQUAL(FIH_CF_BOOT_EXPECTED, FIH_CF_BOOT_EXPECTED + steps[i]);
        for (size_t j = 0u; j < 9u; j++) {
            if (i != j) {
                /* skip one and repeat another: still detected */
                TEST_ASSERT_NOT_EQUAL(FIH_CF_BOOT_EXPECTED,
                                      FIH_CF_BOOT_EXPECTED - steps[i] + steps[j]);
            }
        }
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_valid_image_verifies);
    RUN_TEST(test_ut03_header_rules);
    RUN_TEST(test_ut04_tlv_table);
    RUN_TEST(test_ut07_every_reason_code);
    RUN_TEST(test_ut16_counter_floor);
    RUN_TEST(test_ut08_revocation_rules);
    RUN_TEST(test_ut42_fih);
    return UNITY_END();
}
