/* SPDX-License-Identifier: Apache-2.0 */
#include "imgverify.h"

#include <errno.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

#include "ed25519_port.h"
#include "fih.h"
#include "image.h"
#include "tsn_layout.h"

/* ---- hooks the vendored repo 2 code links against ---------------------- */

/* Ed25519 through OpenSSL 3: one-shot EVP_DigestVerify, no separate digest
 * (Ed25519 hashes internally, RFC 8032). This is the gateway's definition of
 * the hook the vendored repo 2 code calls; the vendored ed25519_port.h
 * header still describes repo 2's own Monocypher implementation, which is
 * not what links here. */
uint32_t ed25519_verify(const uint8_t sig[64], const uint8_t pk[32], const uint8_t *msg, size_t len)
{
	EVP_PKEY *key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, pk, 32);
	EVP_MD_CTX *ctx = EVP_MD_CTX_new();
	uint32_t rc = FIH_FAILURE;

	if (key && ctx && EVP_DigestVerifyInit(ctx, NULL, NULL, NULL, key) == 1 &&
	    EVP_DigestVerify(ctx, sig, 64, msg, len) == 1)
		rc = FIH_SUCCESS;
	EVP_MD_CTX_free(ctx);
	EVP_PKEY_free(key);
	return rc;
}

/* The fault-injection delays need random numbers; on Linux they are cheap. */
uint8_t fih_rand8(void)
{
	uint8_t r = 0;

	if (getrandom(&r, 1, GRND_NONBLOCK) != 1)
		r = 0x5A;
	return r;
}

/* ---- helpers ------------------------------------------------------------- */

uint32_t gw_crc32(const uint8_t *p, size_t n)
{
	uint32_t crc = 0xFFFFFFFFu; /* zlib CRC-32, as repo 2's 0x37 reply */

	for (size_t i = 0; i < n; i++) {
		crc ^= p[i];
		for (int k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
	}
	return crc ^ 0xFFFFFFFFu;
}

static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

int node_boot_state_parse(const uint8_t *d, size_t len, struct node_boot_state *o)
{
	if (len < 32)
		return -EBADMSG;
	memset(o, 0, sizeof(*o));
	o->mode = d[0];
	o->active_slot = d[1];
	o->running_slot = d[2];
	o->slot_state[0] = d[3];
	o->slot_state[1] = d[4];
	o->slot_state[2] = d[5];
	o->trial_attempts = d[6];
	o->last_reason = d[7];
	o->version[0] = be32(&d[8]);
	o->version[1] = be32(&d[12]);
	o->version[2] = be32(&d[16]);
	o->app_floor = be32(&d[20]);
	o->key_serial_floor = (uint16_t)((d[24] << 8) | d[25]);
	o->root_revoked_mask = d[26];
	o->flags = d[27];
	o->meta_seq = be32(&d[28]);
	/* A, B, the golden image (recovery) or none */
	if (o->running_slot > TSN_SLOT_GOLDEN && o->running_slot != TSN_SLOT_NONE)
		return -EBADMSG;
	return 0;
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int keyset_add_hex(struct keyset *ks, unsigned int index, const char *hex)
{
	uint8_t key[32];
	uint8_t any = 0;

	if (index >= IMG_ROOTS)
		return -EINVAL;
	for (int i = 0; i < 32; i++) {
		int hi = hexval(hex[2 * i]), lo = hi < 0 ? -1 : hexval(hex[2 * i + 1]);

		if (hi < 0 || lo < 0)
			return -EINVAL;
		key[i] = (uint8_t)((hi << 4) | lo);
		any |= key[i];
	}
	/* Exactly 64 hex characters: a 65th hex digit means the line is longer
	 * than a key, and is rejected rather than silently truncated. */
	if (hexval(hex[64]) >= 0)
		return -EINVAL;
	/* The all-zero key decodes to a small-order Ed25519 point and must
	 * never be a trusted root (book chapter 29 section 29.14). */
	if (any == 0)
		return -EINVAL;
	/* Only commit the root once the whole line has validated, so a bad line
	 * never leaves a partly written root behind. */
	memcpy(ks->root[index], key, sizeof(key));
	ks->present[index] = true;
	return 0;
}

int keyset_load(struct keyset *ks, const char *dir)
{
	int found = 0;

	for (unsigned int i = 0; i < IMG_ROOTS; i++) {
		char path[512], hex[80];
		FILE *f;

		snprintf(path, sizeof(path), "%s/root%u.pub", dir, i);
		f = fopen(path, "re");
		if (!f)
			continue;
		if (fgets(hex, sizeof(hex), f) && keyset_add_hex(ks, i, hex) == 0)
			found++;
		fclose(f);
	}
	return found > 0 ? found : -ENOENT;
}

/* A root the gateway has not loaded is treated as revoked: keycert_check()
 * then returns RSN_ROOT_REVOKED before any signature check. This matters
 * because an absent root was filled with 32 zero bytes, and the all-zero
 * Ed25519 key is a small-order point: OpenSSL accepts a forged R=identity,
 * S=0 signature against it for about one message in four (GW-IMG-05, book
 * chapter 29 section 29.14). Rejecting the certificate on the missing root
 * closes that before the signature is ever examined. */
static int run_verify(const uint8_t *img, size_t len, const struct keyset *ks, uint8_t slot_id,
		      uint32_t app_floor, uint16_t serial_floor, uint8_t revoked, bool production,
		      struct img_summary *out)
{
	static uint8_t roots[IMG_ROOTS][32];
	uint32_t base = slot_id == TSN_SLOT_B ? TSN_SLOT_B_BASE : TSN_SLOT_A_BASE;
	uint8_t absent = 0;
	uint8_t *slot;
	verify_policy_t pol;
	image_info_t info;
	uint8_t reason = RSN_SIZE;
	image_parsed_t p;

	if (len < IMG_HDR_SIZE || len > TSN_SLOT_AB_SIZE)
		return out->reason = RSN_SIZE, -EINVAL; /* GW-IMG-04: bigger than a slot */
	/* repo 2 verifies a whole slot: pad the file with erased flash */
	slot = malloc(TSN_SLOT_AB_SIZE);
	if (!slot)
		return out->reason = RSN_FLASH,
		       -ENOMEM; /* not RSN_OK: the log must not read "ok" */
	memset(slot, 0xFF, TSN_SLOT_AB_SIZE);
	memcpy(slot, img, len);

	for (unsigned int i = 0; i < IMG_ROOTS; i++) {
		if (ks->present[i]) {
			memcpy(roots[i], ks->root[i], 32);
		} else {
			memset(roots[i], 0, 32);
			absent |= (uint8_t)(1u << i);
		}
	}
	memset(&pol, 0, sizeof(pol));
	pol.roots = (const uint8_t(*)[32])roots;
	pol.app_floor = app_floor;
	pol.golden_floor = app_floor;
	pol.key_serial_floor = serial_floor;
	pol.root_revoked_mask = (uint8_t)(revoked | absent);
	pol.production = production;
	pol.board_id = TSN_BOARD_ID;
	pol.board_rev = ks->board_rev;
	pol.flash_kb = ks->flash_kb;

	(void)image_verify(slot, base, TSN_SLOT_AB_SIZE, slot_id, VERIFY_AT_INSTALL, &pol, &info,
			   &reason);
	out->reason = reason;
	out->slot_id = slot_id;
	out->slot_base = base;
	if (image_parse(slot, TSN_SLOT_AB_SIZE, base, slot_id, &p) == RSN_OK) {
		out->load_addr = p.load_addr;
		out->version = image_pack_version(p.sv_major, p.sv_minor, p.sv_patch);
		out->sec_counter = p.sec_counter;
		out->image_len = p.end_off;
	}
	out->key_serial = info.key_serial;
	free(slot);
	if (reason != RSN_OK)
		return -EPERM;
	/* An independent digest of exactly what will be sent (GW-IMG-06) */
	{
		unsigned int dl = 0;

		if (out->image_len == 0 || out->image_len > len ||
		    EVP_Digest(img, out->image_len, out->sha256, &dl, EVP_sha256(), NULL) != 1)
			return out->reason = RSN_HASH,
			       -EIO; /* not RSN_OK: the digest step failed */
		out->crc32 = gw_crc32(img, out->image_len);
	}
	return 0;
}

int imgverify_offline(const uint8_t *img, size_t len, const struct keyset *ks,
		      struct img_summary *out)
{
	uint8_t slot_id;

	memset(out, 0, sizeof(*out));
	if (len < IMG_HDR_SIZE) {
		out->reason = RSN_SIZE;
		return -EINVAL;
	}
	slot_id = img[0x13]; /* the slot named in the header */
	if (slot_id != TSN_SLOT_A && slot_id != TSN_SLOT_B) {
		out->reason = RSN_SLOT_MISMATCH; /* golden images are bench-only */
		return -EPERM;
	}
	return run_verify(img, len, ks, slot_id, 0, 0, 0, ks->production, out);
}

int imgverify_for_node(const uint8_t *img, size_t len, const struct keyset *ks,
		       const struct node_boot_state *node, struct img_summary *out)
{
	uint8_t target;

	memset(out, 0, sizeof(*out));
	if (node->running_slot == TSN_SLOT_A)
		target = TSN_SLOT_B;
	else if (node->running_slot == TSN_SLOT_B)
		target = TSN_SLOT_A;
	else
		target = TSN_SLOT_A; /* recovery with no running app: slot A */
	if (len < IMG_HDR_SIZE || img[0x13] != target) {
		out->reason = RSN_SLOT_MISMATCH; /* send the inactive slot's build */
		out->slot_id = len >= IMG_HDR_SIZE ? img[0x13] : 0xFF;
		return -EPERM;
	}
	return run_verify(img, len, ks, target, node->app_floor, node->key_serial_floor,
			  node->root_revoked_mask,
			  ks->production || (node->flags & NODE_FLAG_PRODUCTION) != 0, out);
}

const char *img_reason_name(uint8_t r)
{
	static const char *const names[] = {
		"ok",
		"header magic",
		"header fields",
		"slot mismatch",
		"size",
		"tlv format",
		"tlv missing",
		"tlv critical",
		"hardware id",
		"security counter below floor",
		"vector table",
		"hash",
		"certificate format",
		"root revoked",
		"key usage",
		"key revoked",
		"dev key in production",
		"certificate signature",
		"image signature",
		"tail not erased",
		"trial exhausted",
		"flash",
	};
	/* One name per reason code: RSN_FLASH is the last of image_reason_t, so
	 * the table has RSN_FLASH + 1 entries. A reason code added to the
	 * vendored enum without a name here then fails the build. */
	_Static_assert(sizeof(names) / sizeof(names[0]) == RSN_FLASH + 1,
		       "img_reason_name table out of sync with image_reason_t");

	return r < sizeof(names) / sizeof(names[0]) ? names[r] : "unknown";
}
