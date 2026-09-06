/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Node image verification on the gateway (GW-IMG-01 to GW-IMG-06).
 *
 * The gateway runs repo 2's own verifier, image_verify() from the vendored
 * TSN1 library, unchanged: same parser, same order of checks, same reason
 * codes as the bootloader and tsnsign. Only the Ed25519 primitive is
 * different: it is OpenSSL 3 (EVP_DigestVerify on an ED25519 EVP_PKEY,
 * GW-IMG-02) instead of Monocypher, so a bug in the Ed25519 primitive alone
 * cannot pass a bad image through both the gateway and the node. The rest of
 * the chain (parser, TLV rules, SHA-256, certificate format) is repo 2's
 * code on both sides, by design (GW-IMG-01), so only the signature check is
 * independent, not the whole verification.
 *
 * Verification happens in two stages:
 *   1. imgverify_offline(): before any CAN traffic. Header, TLVs, hash,
 *      certificate chain and signature against the gateway's root keys,
 *      for the slot the image was linked for. A tampered image or one
 *      signed by an unknown key stops here, with no traffic (GW-IMG-05).
 *   2. imgverify_for_node(): after reading DID 0xFD00, before any session
 *      change. The image must be the build for the node's inactive slot,
 *      and its security counter and key serial must not be below the
 *      node's floors (GW-IMG-03, anti-rollback at the gateway too).
 */
#ifndef GW_IMGVERIFY_H
#define GW_IMGVERIFY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IMG_ROOTS 3

struct keyset {
	uint8_t root[IMG_ROOTS][32];
	bool present[IMG_ROOTS];
	bool production;    /* refuse DEV-flagged certificates */
	uint16_t board_rev; /* node board revision for the HW_ID range */
	uint16_t flash_kb;  /* node flash size, KB */
};

/* What 22 FD00 told us (repo 2 layout, big-endian, 32 bytes). */
struct node_boot_state {
	uint8_t mode; /* 0 application, 1 recovery, 2 programming */
	uint8_t active_slot;
	uint8_t running_slot;
	uint8_t slot_state[3];
	uint8_t trial_attempts;
	uint8_t last_reason;
	uint32_t version[3]; /* packed semver of A, B, golden */
	uint32_t app_floor;
	uint16_t key_serial_floor;
	uint8_t root_revoked_mask;
	uint8_t flags;
	uint32_t meta_seq;
};
#define NODE_FLAG_PRODUCTION 0x02u
#define NODE_FLAG_TRIAL 0x20u
/* repo 2 v0.2.1: the running TRIAL slot has a pending confirm request;
 * older bootloaders and applications never set it */
#define NODE_FLAG_CONFIRM_REQ 0x40u
/* FD00 slot states (repo 2 uds-contract.md section 4) */
#define NODE_SLOT_TRIAL 0x3Cu
#define NODE_SLOT_CONFIRMED 0xA5u

int node_boot_state_parse(const uint8_t *data, size_t len, struct node_boot_state *out);

struct img_summary {
	uint8_t reason;	 /* repo 2 reason code, 0 = valid */
	uint8_t slot_id; /* slot the image was linked for */
	uint32_t slot_base;
	uint32_t load_addr;
	uint32_t version; /* packed major << 24 | minor << 16 | patch */
	uint32_t sec_counter;
	uint16_t key_serial;
	uint32_t image_len; /* bytes to transfer (header to end of TLVs) */
	uint8_t sha256[32]; /* of those bytes, computed with OpenSSL */
	uint32_t crc32;	    /* of those bytes, for the 0x37 response */
};

/* Keys: <dir>/root0.pub .. root2.pub, each the 32-byte raw Ed25519 public
 * key as 64 hex characters (optionally with a trailing newline). */
int keyset_load(struct keyset *ks, const char *dir);
int keyset_add_hex(struct keyset *ks, unsigned int index, const char *hex64);

int imgverify_offline(const uint8_t *img, size_t len, const struct keyset *ks,
		      struct img_summary *out);
int imgverify_for_node(const uint8_t *img, size_t len, const struct keyset *ks,
		       const struct node_boot_state *node, struct img_summary *out);

const char *img_reason_name(uint8_t reason);
uint32_t gw_crc32(const uint8_t *p, size_t n);

#endif /* GW_IMGVERIFY_H */
