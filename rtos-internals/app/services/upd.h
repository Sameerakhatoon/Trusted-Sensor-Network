/*
 * upd.h - the update agent (spec 6.20). It owns the download state machine
 * and talks to the hardware and to repo 2 only through three interfaces, so
 * the host tests run it against a fake flash (T-HOST-13):
 *
 *   upd_flash_if_t  sector erase, word program, read (repo 1's flash driver)
 *   upd_boot_if_t   boot state (repo 2 lib/bootstate: bs_read, bs_mark_empty,
 *                   bs_mark_pending; the trial is requested by marking the
 *                   inactive slot PENDING with the digest and version)
 *   upd_verify_if_t running SHA-256 and the image check of RID 0xFF01
 *                   (repo 2 lib/image and the Ed25519 wrapper)
 *
 * IDLE -> PROG_SESSION -> ERASING -> ERASED -> RECEIVING -> RECEIVED
 *      -> VERIFIED -> READY, and ABORTED (slot marked empty) from any state.
 */
#ifndef UPD_H
#define UPD_H

#include <stdbool.h>
#include <stdint.h>

#define UPD_SLOT_A_BASE      0x08020000u
#define UPD_SLOT_B_BASE      0x08080000u
#define UPD_SLOT_SIZE        (384u * 1024u)
#define UPD_SECTOR_SIZE      (128u * 1024u)
#define UPD_SECTORS_PER_SLOT 3u
#define UPD_BLOCK_DATA       2048u

/* RID 0xFF01 status bytes (docs/can/uds-application.md). */
enum {
    UPD_CHECK_OK = 0x00,
    UPD_CHECK_SIGNATURE = 0x01,
    UPD_CHECK_COUNTER = 0x02,
    UPD_CHECK_SLOT = 0x03,
    UPD_CHECK_HWID = 0x04,
    UPD_CHECK_DIGEST = 0x05,
    UPD_CHECK_LIBVER = 0x06
};

typedef enum {
    UPD_IDLE = 0,
    UPD_PROG_SESSION,
    UPD_ERASING,
    UPD_ERASED,
    UPD_RECEIVING,
    UPD_RECEIVED,
    UPD_VERIFIED,
    UPD_READY,
    UPD_ABORTED
} upd_state_t;

typedef struct {
    int (*erase_sector)(void *ctx, uint32_t addr); /* 0 or -1 */
    int (*program)(void *ctx, uint32_t addr, const uint8_t *p, uint32_t n);
    int (*read)(void *ctx, uint32_t addr, uint8_t *p, uint32_t n);
    void *ctx;
} upd_flash_if_t;

typedef struct {
    uint8_t active_slot; /* 0 = A, 1 = B */
    bool trial_unconfirmed;
    uint32_t security_floor;
    bool lib_version_ok; /* record-format version matches the bootloader's */
} upd_boot_info_t;

typedef struct {
    int (*read)(void *ctx, upd_boot_info_t *out);
    int (*mark_empty)(void *ctx, uint8_t slot); /* -2: refused by the state rules */
    int (*mark_pending)(void *ctx, uint8_t slot, const uint8_t digest[32], uint32_t version);
    void *ctx;
} upd_boot_if_t;

typedef struct {
    uint32_t version;
    uint32_t security_counter;
    /* The image digest repo 2 defines (SHA-256 from the slot base to the end
     * of the protected region, SB-IMG-05): the bootloader compares its first
     * 8 bytes with the record (SB-META-04), so bs_mark_pending needs this
     * one, not the hash of the bytes received. */
    uint8_t digest[32];
} upd_image_info_t;

typedef struct {
    void (*hash_init)(void *ctx);
    void (*hash_update)(void *ctx, const uint8_t *p, uint32_t n);
    void (*hash_final)(void *ctx, uint8_t digest[32]);
    /* Parse the header and TLVs of the image in the slot, check the
     * signature, load address, hardware ID and that the stated digest equals
     * `digest`; return an UPD_CHECK_* status and fill info. */
    uint8_t (*check)(void *ctx, uint32_t base, uint32_t size, const uint8_t digest[32],
                     upd_image_info_t *info);
    void *ctx;
} upd_verify_if_t;

typedef struct {
    upd_state_t state;
    const upd_flash_if_t *flash;
    const upd_boot_if_t *boot;
    const upd_verify_if_t *verify;
    uint32_t (*now_ms)(void);
    uint8_t slot;
    uint32_t slot_base, announced, received;
    uint8_t next_bsc;
    uint8_t erase_next;
    uint8_t last_check;
    uint8_t digest[32];
    uint32_t erase_ms[UPD_SECTORS_PER_SLOT];
    uint32_t blocks, repeats;
    void (*on_state)(upd_state_t s); /* NODE_STATUS and the supervisor window */
} upd_ctx_t;

void upd_init(upd_ctx_t *u, const upd_flash_if_t *f, const upd_boot_if_t *b,
              const upd_verify_if_t *v, uint32_t (*now_ms)(void));
/* Session hooks: refusal of programming during a trial (FW-UPD-02). */
int upd_session_change(upd_ctx_t *u, uint8_t from, uint8_t to);
/* RID 0xFF00: start the erase (returns UDS_PENDING); upd_erase_step erases
 * one sector per call and returns UDS_PENDING until all are done. */
int upd_erase_start(upd_ctx_t *u);
int upd_erase_step(upd_ctx_t *u);
int upd_request_download(upd_ctx_t *u, uint8_t alfid, uint32_t addr, uint32_t size,
                         uint16_t *max_block);
int upd_transfer_data(upd_ctx_t *u, uint8_t bsc, const uint8_t *data, uint16_t len);
int upd_transfer_exit(upd_ctx_t *u);
/* RID 0xFF01: verify and request the trial; writes one status byte. */
int upd_check(upd_ctx_t *u, uint8_t *status);
/* S3 or N_Cr timeout, or an error: abandon and mark the slot empty. */
void upd_abort(upd_ctx_t *u);
const char *upd_state_name(upd_state_t s);

#endif
