/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Bootloader UDS services (spec s6.13.3): 0x10, 0x11, 0x22, 0x27 (build
 * option TSN_SECURITY_ACCESS), 0x31 routines 0xFF00 and 0xFF01, 0x34,
 * 0x36, 0x37, 0x3E. Hardware is reached only through the backend, so the
 * whole programming flow runs on the host against flashsim (UT-25 to
 * UT-28) and on the target against hal_flash.
 */
#ifndef TSN_UDS_BOOT_H
#define TSN_UDS_BOOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bootstate.h"
#include "image.h"
#include "uds_server.h"

#define UDS_RID_ERASE   0xFF00u
#define UDS_RID_CHECK   0xFF01u
#define UDS_MAX_BLOCK   1024u     /* data bytes per TransferData */
#define UDS_VDD_MIN_MV  2800u     /* SB-UDS-14 */

#define FD10_APPLICATION 0x00u
#define FD10_RECOVERY    0x01u
#define FD10_PROGRAMMING 0x02u

/* DID 0xFD02 counter indexes (backend->counter). */
#define CTR_ISOTP_OVERRUN 0
#define CTR_COBS_DISCARD  1
#define CTR_BUSOFF        2
#define CTR_VERIFY_US     3

typedef struct {
    const bs_flash_if_t *flash;
    const uint8_t *(*map)(void *ctx, uint32_t addr);      /* memory view of flash */
    uint32_t (*vdd_mv)(void *ctx);
    void (*kick)(void *ctx);
    void (*reset)(void *ctx);
    bool (*tx_idle)(void *ctx);
    void (*rng)(void *ctx, uint8_t *buf, size_t n);
    uint32_t (*counter)(void *ctx, int which);
    void *ctx;
    const uint8_t *uid;                                  /* 12 bytes */
    verify_policy_t base_policy;                          /* roots, board, production */
    bool prot_mismatch;                                   /* SB-PROT-05 */
    uint8_t flags_fd00;                                   /* byte 27 bits from protection */
    uint32_t bl_version;                                  /* packed semver */
    const uint8_t *boot_share;                            /* DID 0xFD01 source */
    uint8_t recovery_reason;
} uds_boot_backend_t;

typedef struct {
    const uds_boot_backend_t *be;
    bool erased[3];
    /* long erase */
    uint8_t erase_slot;
    uint8_t erase_next;
    /* download */
    bool dl_active;
    uint8_t dl_slot;
    uint32_t dl_size, dl_received;
    uint8_t dl_expect, dl_last;
    bool dl_have_last;
    uint32_t dl_crc;
    bool xfer_done;
    uint8_t xfer_slot;
    /* reset */
    bool reset_pending;
    uint32_t reset_at;
    /* SecurityAccess */
    uint8_t seed[16];
    bool seed_valid;
    uint8_t sa_attempts;
    uint32_t sa_locked_until;
    bool sa_locked;
    /* statistics for DID 0xFD02 */
    uint32_t last_verify_us;
} uds_boot_t;

extern const uds_service_t uds_boot_services[];
extern const size_t uds_boot_services_n;

void uds_boot_init(uds_boot_t *b, const uds_boot_backend_t *be);
/* Call from the main loop after uds_tick(): delayed ECU reset. */
void uds_boot_tick(uds_ctx_t *c);
/* Session change from S3 expiry: abort any transfer (SB-UDS-05). */
void uds_boot_on_session(uds_ctx_t *c, uint8_t session);
/* Execution mode for 0xFD10 and 0xFD00 byte 0. */
uint8_t uds_boot_mode(const uds_ctx_t *c);

/* DID 0xFD00, the boot state (32 bytes); shared with repo 3's application
 * server so the tester has one parser. */
typedef struct {
    uint8_t mode;
    uint8_t running_slot;
    uint32_t golden_version;
    uint8_t flags;            /* byte 27 */
} fd00_runtime_t;
void uds_did_fd00_encode(const bs_state_t *st, const fd00_runtime_t *rt, uint8_t out[32]);
int  uds_did_read(uds_ctx_t *c, uint16_t did, uint8_t *out, size_t cap);

#endif /* TSN_UDS_BOOT_H */
