/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Power-safe boot state store in flash sectors S2 and S3 (spec s6.5).
 *
 * The same source is built into the bootloader (with TSN_BOOTLOADER) and
 * into repo 3's application (without). The application may only:
 *   - read the state and the CONFIG record,
 *   - mark the inactive slot EMPTY before erasing it,
 *   - mark it PENDING after writing and pre-verifying an image (this is
 *     the "request trial" step),
 *   - request confirmation of the running trial image,
 *   - write the CONFIG record (node number) at provisioning.
 * Floors, the active slot and the BAD/CONFIRMED states are written only
 * by the bootloader (SB-META-08, transition table s6.3.4).
 *
 * Storage: an append-only log of 64-byte records, CRC-32 over bytes 0 to
 * 59, sequence numbers, two sectors used as a ping-pong pair. The newest
 * valid record wins; a torn record fails its CRC and the previous one
 * stays in force (SB-META-07).
 */
#ifndef TSN_BOOTSTATE_H
#define TSN_BOOTSTATE_H

#include <stdbool.h>
#include <stdint.h>

#include "flash_if.h"

#define BS_API_VERSION 1u

typedef enum {
    BS_OK = 0,
    BS_ERR_FLASH = -1,
    BS_ERR_STATE = -2,
    BS_ERR_DIGEST = -3,
    BS_ERR_FULL = -4,
    BS_ERR_ARG = -5
} bs_err_t;

/* Per-slot state encodings (s6.3.3), far apart in Hamming distance. */
#define BS_ST_EMPTY     0xFFu
#define BS_ST_PENDING   0x5Au
#define BS_ST_TRIAL     0x3Cu
#define BS_ST_CONFIRMED 0xA5u
#define BS_ST_BAD       0x00u

/* flags byte (record offset 0x0F); unused bits read 1 in flash and are
 * reported as 0 here. */
#define BS_FLAG_CONFIRM_REQ   0x01u
#define BS_FLAG_OTP_TAMPER    0x02u
#define BS_FLAG_PROT_MISMATCH 0x04u
#define BS_FLAGS_DEFINED      0x07u

/* last_event codes (record offset 0x1B). */
#define BS_EV_NONE        0u
#define BS_EV_INSTALL     1u
#define BS_EV_TRIAL_START 2u
#define BS_EV_TRIAL_RETRY 3u
#define BS_EV_CONFIRM_REQ 4u
#define BS_EV_COMMIT      5u
#define BS_EV_ROLLBACK    6u
#define BS_EV_ERASE       7u
#define BS_EV_GOLDEN      8u
#define BS_EV_RECOVERY    9u
#define BS_EV_COMPACT     10u
#define BS_EV_PROVISION   11u

#ifndef TSN_MAX_TRIAL_ATTEMPTS
#define TSN_MAX_TRIAL_ATTEMPTS 3u
#endif

/* Records per sector: (16384 - 64) / 64 = 255. Test builds (EM-05) set a
 * small capacity to force compaction often. */
#ifndef TSN_BS_RECORDS_PER_SECTOR
#define TSN_BS_RECORDS_PER_SECTOR 255u
#endif

#define BS_RECORD_SIZE      64u
#define BS_REC_MAGIC        0x52545342u /* "BSTR" */
#define BS_CFG_MAGIC        0x47464342u /* "BCFG" */
#define BS_SEC_MAGIC        0x43455342u /* "BSEC" */
#define BS_REC_VERSION      1u
#define BS_SEC_FORMAT       1u
#define BS_SEQ_MAX_JUMP     0x00100000u /* s6.5.6 item 2 */

typedef struct {
    uint8_t  active_slot;      /* 0 A, 1 B, 2 golden, 0xFF none */
    uint8_t  trial_slot;       /* 0, 1 or 0xFF */
    uint8_t  trial_attempts;
    uint8_t  flags;            /* BS_FLAG_* */
    uint8_t  state[3];         /* A, B, golden */
    uint32_t sec_floor, golden_sec_floor;
    uint16_t key_serial_floor;
    uint8_t  root_revoked_mask;
    uint8_t  digest_prefix[2][8];
    uint32_t version[2];
    uint32_t seq;
    /* Fields beyond the spec's minimum struct (additive, API v1). */
    uint8_t  last_event;
    uint8_t  last_reason;
    uint32_t boot_count;
    bool     valid;            /* false: no record found (unprovisioned) */
} bs_state_t;

/* CONFIG record (owned contract, see docs/image-format.md s"Boot state").
 * node_number 1 to 8 (index = number - 1 in UDS CAN IDs); 0xFF unset. */
typedef struct {
    uint8_t  node_number;
    uint32_t seq;
    bool     valid;
} bs_config_t;

typedef struct {
    uint32_t writes_since_init;   /* SB-META-09, DID 0xFD02 */
    uint32_t erase_count[2];      /* from the sector headers */
    uint8_t  active_sector;       /* 0 = S2, 1 = S3, 0xFF none */
    uint16_t free_records;        /* blank locations left in the active sector */
} bs_stats_t;

bs_err_t bs_init(const bs_flash_if_t *flash);
bs_err_t bs_read(bs_state_t *out);
bs_err_t bs_get_config(bs_config_t *out);
/* Node index for the UDS IDs: node_number - 1, or 0 if unset. */
uint8_t  bs_node_index(void);
void     bs_get_stats(bs_stats_t *out);

/* Application-side operations (repo 3). With no valid STATE record (a store
 * this bootloader never provisioned) all three return BS_ERR_STATE and write
 * nothing; the application's UDS server answers NRC 0x22. */
bs_err_t bs_mark_empty(uint8_t slot);
bs_err_t bs_mark_pending(uint8_t slot, const uint8_t digest[32], uint32_t version);
bs_err_t bs_confirm_current(void);
bs_err_t bs_set_node_number(uint8_t node_number);

/* Default state of an unprovisioned node (no valid record). */
void bs_default_state(bs_state_t *out);

/* DID 0xFD00 byte 27 bits that come from the store rather than from the
 * caller (docs/uds-contract.md section 4). Bit 6: the running TRIAL slot
 * has asked to be confirmed and the bootloader has not yet committed it
 * (cleared at the next boot). Pure: works on any bs_state_t, so the
 * bootloader and the application report the same value. OR it into byte 27,
 * or use uds_did_fd00_encode(), which does. */
#define BS_FD00_CONFIRM_REQ 0x40u
uint8_t bs_fd00_flags(const bs_state_t *st);

#if defined(TSN_BOOTLOADER)
/* Bootloader only: append a record describing the whole next state. */
bs_err_t bs_boot_transition(const bs_state_t *next, uint8_t event, uint8_t reason);
#endif

/* Record codec, exposed for tsnsign, the unit tests and the fuzzer. */
void     bs_encode_record(const bs_state_t *st, uint8_t event, uint8_t reason,
                          uint8_t out[BS_RECORD_SIZE]);
bool     bs_decode_record(const uint8_t in[BS_RECORD_SIZE], bs_state_t *st);

#endif /* TSN_BOOTSTATE_H */
