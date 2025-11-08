/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TSN1 image format (spec s6.7; normative copy docs/image-format.md).
 *
 *   slot base + 0x000  header (32 bytes) + 0xFF fill to 0x200     hashed
 *   slot base + 0x200  payload: vector table first                hashed
 *                      protected TLV area                         hashed
 *                      unprotected TLV area: SHA256, KEY_CERT, ED25519_SIG
 *                      0xFF to the end of the slot (checked at install)
 *
 * All multi-byte fields are little-endian (SB-IMG-02).
 */
#ifndef TSN_IMAGE_H
#define TSN_IMAGE_H

#include <stdbool.h>
#include <stdint.h>

#include "fih.h"

#define IMG_MAGIC            0x314E5354u /* "TSN1" */
#define IMG_HDR_VERSION      1u
#define IMG_HDR_SIZE         0x0200u
#define IMG_HDR_USED         0x20u
#define IMG_TYPE_APP         0x01u
#define IMG_TYPE_GOLDEN      0x02u
#define IMG_FLAG_DEV_SIGNED  0x00000001u

#define TLV_PROT_MAGIC       0x7408u
#define TLV_UNPROT_MAGIC     0x7409u
#define TLV_CRITICAL_BIT     0x8000u

#define TLV_SEMVER           0x0101u /* 8: u8 major, u8 minor, u16 patch, u32 build */
#define TLV_SEC_COUNTER      0x0102u /* 4 */
#define TLV_HW_ID            0x0103u /* 8: board, rev min, rev max, flash KB */
#define TLV_BUILD_ID         0x0104u /* 20 */
#define TLV_MIN_KEY_SERIAL   0x0105u /* 2, optional */
#define TLV_REVOKE_ROOTS     0x8106u /* 1, optional, critical */
#define TLV_TRIAL_DEADLINE   0x0107u /* 2, optional */
#define TLV_SHA256           0x0201u /* 32 */
#define TLV_KEY_CERT         0x0202u /* 112 */
#define TLV_ED25519_SIG      0x0203u /* 64 */

#define UNPROT_TLV_TOTAL     224u    /* 4 + 36 + 116 + 68 */

#define KCRT_MAGIC           0x5452434Bu /* "KCRT" */
#define KCRT_VERSION         1u
#define KCRT_SIZE            112u
#define KCRT_SIGNED_LEN      48u
#define KCRT_USAGE_APP       0x01u
#define KCRT_USAGE_GOLDEN    0x02u
#define KCRT_USAGE_DIAG      0x04u
#define KCRT_FLAG_DEV        0x01u
#define KCRT_BOARD_ANY       0xFFFFu
#define TSN_ROOT_COUNT       3u

#define TRIAL_DEADLINE_DEFAULT 120u

/* Domain-separation prefixes (ADR-05, SB-CRY-04). */
#define CTX_IMG "TSN1-IMG" /* 8 bytes */
#define CTX_KC  "TSN1-KC"  /* 7 bytes */
#define CTX_SA  "TSN1-SA"  /* 7 bytes, SecurityAccess */

/* Reason codes (s6.8.4), shared with boot, UDS 0xFF01, metadata and tsnsign. */
typedef enum {
    RSN_OK = 0x00,
    RSN_HDR_MAGIC = 0x01,
    RSN_HDR_FIELDS = 0x02,
    RSN_SLOT_MISMATCH = 0x03,
    RSN_SIZE = 0x04,
    RSN_TLV_FORMAT = 0x05,
    RSN_TLV_MISSING = 0x06,
    RSN_TLV_CRITICAL = 0x07,
    RSN_HW_ID = 0x08,
    RSN_COUNTER_LOW = 0x09,
    RSN_VECTOR = 0x0A,
    RSN_HASH = 0x0B,
    RSN_CERT_FORMAT = 0x0C,
    RSN_ROOT_REVOKED = 0x0D,
    RSN_KEY_USAGE = 0x0E,
    RSN_KEY_REVOKED = 0x0F,
    RSN_DEV_KEY = 0x10,
    RSN_CERT_SIG = 0x11,
    RSN_IMG_SIG = 0x12,
    RSN_TAIL = 0x13,
    RSN_TRIAL_EXHAUSTED = 0x14,
    RSN_FLASH = 0x15
} image_reason_t;

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  root_index;
    uint8_t  key_usage;
    uint8_t  flags;
    uint16_t key_serial;
    uint16_t board_id;
    uint32_t reserved;
    const uint8_t *public_key; /* 32 bytes */
    const uint8_t *signature;  /* 64 bytes */
    const uint8_t *raw;        /* 112 bytes */
} keycert_t;

/* Everything image_parse() learns, with offsets relative to the slot base. */
typedef struct {
    uint32_t payload_size;
    uint32_t load_addr;
    uint16_t prot_tlv_size;
    uint8_t  image_type;
    uint8_t  slot_id;
    uint32_t flags;
    uint32_t prot_off;      /* start of the protected TLV area */
    uint32_t unprot_off;    /* start of the unprotected TLV area */
    uint32_t end_off;       /* first byte after the unprotected area */
    uint8_t  sv_major, sv_minor;
    uint16_t sv_patch;
    uint32_t sv_build;
    uint32_t sec_counter;
    uint16_t hw_board, hw_rev_min, hw_rev_max, hw_flash_kb;
    bool     has_build_id;
    const uint8_t *build_id;
    bool     has_min_key_serial;
    uint16_t min_key_serial;
    bool     has_revoke_roots;
    uint8_t  revoke_roots;
    bool     has_trial_deadline;
    uint16_t trial_deadline_s;
    const uint8_t *sha256;  /* 32 bytes inside the image */
    const uint8_t *kcert;   /* 112 bytes */
    const uint8_t *sig;     /* 64 bytes */
} image_parsed_t;

typedef enum { VERIFY_AT_BOOT = 0, VERIFY_AT_INSTALL = 1 } verify_ctx_t;

typedef struct {
    uint8_t  digest[32];
    uint8_t  cert_digest[32];   /* measured-boot entry 4 */
    uint32_t version;           /* packed semver: major<<24 | minor<<16 | patch */
    uint32_t sec_counter;
    uint16_t key_serial;
    uint8_t  root_index;
    uint8_t  image_type;
    uint16_t trial_deadline_s;
    uint16_t min_key_serial;    /* 0 if absent */
    uint8_t  revoke_roots;      /* 0 if absent */
    uint32_t vtor;
    uint32_t initial_msp;
    uint32_t reset_vector;
    uint32_t payload_size;
    uint32_t cf_count;          /* FIH control-flow counter reached */
} image_info_t;

typedef struct {
    const uint8_t (*roots)[32]; /* TSN_ROOT_COUNT compiled-in root public keys */
    uint32_t app_floor;
    uint32_t golden_floor;
    uint16_t key_serial_floor;
    uint8_t  root_revoked_mask;
    bool     production;        /* rejects DEV certificates (SB-KEY-03) */
    uint16_t board_id;
    uint16_t board_rev;
    uint16_t flash_kb;          /* value of the flash size register */
    void   (*kick)(void);       /* optional: watchdog kick between 4 KB steps */
} verify_policy_t;

static inline uint32_t image_pack_version(uint8_t major, uint8_t minor, uint16_t patch)
{
    return ((uint32_t)major << 24) | ((uint32_t)minor << 16) | (uint32_t)patch;
}

/* Header and TLV checks only (no crypto). img points at the slot base and
 * img_len bytes are readable (the slot size). Returns a reason code. */
uint8_t image_parse(const uint8_t *img, uint32_t img_len, uint32_t slot_base, uint8_t slot_id,
                    image_parsed_t *out);

/* Key certificate decode and format checks. */
uint8_t keycert_parse(const uint8_t raw[KCRT_SIZE], keycert_t *out);

/* HW_ID TLV against the board (SB-IMG-08). */
uint8_t hwid_check(const image_parsed_t *p, const verify_policy_t *pol);

/* Full verification in the order of SB-CRY-01. *reason gets the reason
 * code; the return value (an fih value) is FIH_SUCCESS only if every
 * check passed. */
uint32_t image_verify(const uint8_t *img, uint32_t slot_base, uint32_t slot_size, uint8_t slot_id,
                     verify_ctx_t ctx, const verify_policy_t *pol, image_info_t *out,
                     uint8_t *reason);

/* Certificate chain check shared with SecurityAccess (DIAG usage). */
uint8_t keycert_check(const keycert_t *kc, uint8_t needed_usage, const verify_policy_t *pol);

#endif /* TSN_IMAGE_H */
