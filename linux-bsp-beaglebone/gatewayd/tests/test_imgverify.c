/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T-HOST-18 to T-HOST-21: node image verification on the gateway, with
 * repo 2's verifier and OpenSSL's Ed25519.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "imgverify.h"
#include "unity.h"

static struct keyset KS;

static uint8_t *load(const char *name, size_t *len)
{
	char path[512];
	FILE *f;
	uint8_t *b = malloc(512 * 1024);

	snprintf(path, sizeof(path), VECTORS "/images/%s", name);
	f = fopen(path, "rb");
	TEST_ASSERT_NOT_NULL_MESSAGE(f, path);
	*len = fread(b, 1, 512 * 1024, f);
	fclose(f);
	return b;
}

static uint8_t check(const char *name)
{
	struct img_summary s;
	size_t len;
	uint8_t *b = load(name, &len);

	(void)imgverify_offline(b, len, &KS, &s);
	free(b);
	return s.reason;
}

void setUp(void)
{
	memset(&KS, 0, sizeof(KS));
	TEST_ASSERT_GREATER_THAN(0, keyset_load(&KS, VECTORS "/images"));
	KS.board_rev = 1;
	KS.flash_kb = 1024;
}

void tearDown(void) {}

/* T-HOST-19 */
static void test_good_images_verify(void)
{
	struct img_summary s;
	size_t len;
	uint8_t *b = load("good-a.simg", &len);

	TEST_ASSERT_EQUAL_INT(0, imgverify_offline(b, len, &KS, &s));
	TEST_ASSERT_EQUAL_UINT8(RSN_OK, s.reason);
	TEST_ASSERT_EQUAL_UINT8(0, s.slot_id);
	TEST_ASSERT_EQUAL_HEX32(0x01020000u, s.version);
	TEST_ASSERT_EQUAL_UINT32(5, s.sec_counter);
	TEST_ASSERT_EQUAL_UINT32(len, s.image_len);
	TEST_ASSERT_EQUAL_HEX32(0x08020200u, s.load_addr);
	free(b);
	TEST_ASSERT_EQUAL_UINT8(RSN_OK, check("good-b.simg"));
}

/* T-HOST-20 */
static void test_modified_byte_rejected(void)
{
	TEST_ASSERT_EQUAL_UINT8(RSN_HASH, check("tampered-a.simg"));
}

static void test_unknown_root_rejected(void)
{
	TEST_ASSERT_EQUAL_UINT8(RSN_CERT_SIG, check("unknown-key-a.simg"));
}

/*
 * GW-IMG-05: a certificate that names a root the gateway did not load must
 * be rejected before its signature is checked. The test keyset loads only
 * root0.pub, so roots 1 and 2 are absent.
 *
 * missing-root-a names root 1 with an honest rogue signature: before the
 * fix the gateway reached the signature check (against an all-zero key) and
 * failed it as RSN_CERT_SIG. forged-zero-a names root 1 with the forged
 * R=identity, S=0 signature that OpenSSL accepts against the all-zero key
 * about one message in four: before the fix that certificate, and the whole
 * image signed by its own key, verified as RSN_OK. Both must now stop at
 * RSN_ROOT_REVOKED, the reason the absent root earns.
 */
static void test_absent_root_rejected_before_signature(void)
{
	TEST_ASSERT_EQUAL_UINT8(RSN_ROOT_REVOKED, check("missing-root-a.simg"));
	TEST_ASSERT_EQUAL_UINT8(RSN_ROOT_REVOKED, check("forged-zero-a.simg"));
}

/* keyset_add_hex() rejects an over-length line and an all-zero key, and a
 * rejected line never overwrites a root loaded earlier. */
static void test_keyset_add_hex_rejects_and_keeps(void)
{
	static const char good[] =
		"11223344556677889900aabbccddeeff00112233445566778899aabbccddeeff";
	static const char zero[] =
		"0000000000000000000000000000000000000000000000000000000000000000";
	static const char toolong[] =
		"11223344556677889900aabbccddeeff00112233445566778899aabbccddeeff0";
	struct keyset ks;

	memset(&ks, 0, sizeof(ks));
	TEST_ASSERT_EQUAL_INT(0, keyset_add_hex(&ks, 0, good));
	TEST_ASSERT_TRUE(ks.present[0]);
	TEST_ASSERT_EQUAL_INT(-EINVAL, keyset_add_hex(&ks, 0, zero));
	TEST_ASSERT_EQUAL_INT(-EINVAL, keyset_add_hex(&ks, 0, toolong));
	/* still the good key, untouched */
	TEST_ASSERT_TRUE(ks.present[0]);
	TEST_ASSERT_EQUAL_UINT8(0x11, ks.root[0][0]);
	TEST_ASSERT_EQUAL_UINT8(0xff, ks.root[0][31]);
}

/* T-HOST-18: malformed images */
static void test_malformed_rejected(void)
{
	TEST_ASSERT_NOT_EQUAL(RSN_OK, check("truncated-a.simg"));
	TEST_ASSERT_EQUAL_UINT8(RSN_TLV_FORMAT, check("tlv-loop-a.simg"));
	TEST_ASSERT_EQUAL_UINT8(RSN_SIZE, check("big-a.simg"));   /* GW-IMG-04 */
	{
		struct img_summary s;
		uint8_t junk[600];

		memset(junk, 0xA5, sizeof(junk));
		TEST_ASSERT_NOT_EQUAL(0, imgverify_offline(junk, sizeof(junk), &KS, &s));
		TEST_ASSERT_NOT_EQUAL(0, imgverify_offline(junk, 10, &KS, &s));
	}
}

/* T-HOST-21: hardware ID */
static void test_wrong_hwid_rejected(void)
{
	TEST_ASSERT_EQUAL_UINT8(RSN_HW_ID, check("wrong-hwid-a.simg"));
}

/* T-HOST-21: anti-rollback against the node's floor, and the slot build */
static void test_node_floor_and_slot(void)
{
	struct node_boot_state n;
	struct img_summary s;
	size_t len;
	uint8_t *low = load("low-counter-a.simg", &len), *good;

	memset(&n, 0, sizeof(n));
	n.running_slot = 1;   /* B runs, A is the target */
	n.app_floor = 5;
	TEST_ASSERT_EQUAL_INT(0, imgverify_offline(low, len, &KS, &s));   /* valid by itself */
	TEST_ASSERT_NOT_EQUAL(0, imgverify_for_node(low, len, &KS, &n, &s));
	TEST_ASSERT_EQUAL_UINT8(RSN_COUNTER_LOW, s.reason);
	free(low);
	good = load("good-a.simg", &len);
	TEST_ASSERT_EQUAL_INT(0, imgverify_for_node(good, len, &KS, &n, &s));   /* equal: ok */
	n.running_slot = 0;   /* A runs: the A build is the wrong one */
	TEST_ASSERT_NOT_EQUAL(0, imgverify_for_node(good, len, &KS, &n, &s));
	TEST_ASSERT_EQUAL_UINT8(RSN_SLOT_MISMATCH, s.reason);
	n.running_slot = 1;
	n.root_revoked_mask = 0x01;   /* the node revoked root 0 */
	TEST_ASSERT_NOT_EQUAL(0, imgverify_for_node(good, len, &KS, &n, &s));
	TEST_ASSERT_EQUAL_UINT8(RSN_ROOT_REVOKED, s.reason);
	n.root_revoked_mask = 0;
	n.flags = NODE_FLAG_PRODUCTION;   /* the test certificate is a DEV one */
	TEST_ASSERT_NOT_EQUAL(0, imgverify_for_node(good, len, &KS, &n, &s));
	TEST_ASSERT_EQUAL_UINT8(RSN_DEV_KEY, s.reason);
	free(good);
}

/* GW-IMG-06: digest and CRC-32 of what is sent */
static void test_digest_and_crc(void)
{
	struct img_summary s;
	size_t len;
	uint8_t *b = load("good-b.simg", &len);

	TEST_ASSERT_EQUAL_INT(0, imgverify_offline(b, len, &KS, &s));
	TEST_ASSERT_EQUAL_HEX32(gw_crc32(b, len), s.crc32);
	TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, gw_crc32((const uint8_t *)"123456789", 9));
	free(b);
}

static void test_fd00_parse(void)
{
	uint8_t d[32] = { 0, 1, 1, 2, 2, 0, 1, 0, 0x01, 0x02, 0x00, 0x00, 0x01, 0x03, 0, 0,
			  0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 7, 0, 3, 0x04, 0x22, 0, 0, 1, 0 };
	struct node_boot_state n;

	TEST_ASSERT_EQUAL_INT(0, node_boot_state_parse(d, 32, &n));
	TEST_ASSERT_EQUAL_UINT8(1, n.running_slot);
	TEST_ASSERT_EQUAL_HEX32(0x01020000u, n.version[0]);
	TEST_ASSERT_EQUAL_HEX32(0x01030000u, n.version[1]);
	TEST_ASSERT_EQUAL_UINT32(7, n.app_floor);
	TEST_ASSERT_EQUAL_UINT16(3, n.key_serial_floor);
	TEST_ASSERT_EQUAL_HEX8(0x22, n.flags);
	TEST_ASSERT_EQUAL_UINT32(256, n.meta_seq);
	TEST_ASSERT_NOT_EQUAL(0, node_boot_state_parse(d, 31, &n));
	/* a node running its golden image in recovery reports slot 2 */
	d[2] = 2;
	TEST_ASSERT_EQUAL_INT(0, node_boot_state_parse(d, 32, &n));
	TEST_ASSERT_EQUAL_UINT8(2, n.running_slot);
	d[2] = 3;
	TEST_ASSERT_NOT_EQUAL(0, node_boot_state_parse(d, 32, &n));
}

/* a golden-image node is updated into slot A */
static void test_golden_node_targets_slot_a(void)
{
	struct node_boot_state n;
	struct img_summary s;
	size_t len;
	uint8_t *a = load("good-a.simg", &len);

	memset(&n, 0, sizeof(n));
	n.running_slot = 2;
	TEST_ASSERT_EQUAL_INT(0, imgverify_for_node(a, len, &KS, &n, &s));
	TEST_ASSERT_EQUAL_UINT8(0, s.slot_id);
	free(a);
}

int main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_good_images_verify);
	RUN_TEST(test_modified_byte_rejected);
	RUN_TEST(test_unknown_root_rejected);
	RUN_TEST(test_absent_root_rejected_before_signature);
	RUN_TEST(test_keyset_add_hex_rejects_and_keeps);
	RUN_TEST(test_malformed_rejected);
	RUN_TEST(test_wrong_hwid_rejected);
	RUN_TEST(test_node_floor_and_slot);
	RUN_TEST(test_digest_and_crc);
	RUN_TEST(test_fd00_parse);
	RUN_TEST(test_golden_node_targets_slot_a);
	return UNITY_END();
}
