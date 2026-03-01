/*
 * upd.c - the update agent state machine (spec 6.20, FW-UPD-01 to 12).
 *
 * The F407 flash is a single bank: every erase and program stalls the CPU
 * (RM0090 section 3.5 to 3.6). The agent therefore erases one 128 KB sector
 * per call so the UDS layer can send NRC 0x78 before each one (ADR-005), and
 * programs each 2 KB block in one call and reads it back.
 */
#include "upd.h"

#include <string.h>

#include "can_ids.h"
#include "uds.h"

#define NRC(x) (-(int)(x))

static void set_state(upd_ctx_t *u, upd_state_t s)
{
    u->state = s;
    if (u->on_state != NULL) {
        u->on_state(s);
    }
}

void upd_init(upd_ctx_t *u, const upd_flash_if_t *f, const upd_boot_if_t *b,
              const upd_verify_if_t *v, uint32_t (*now_ms)(void))
{
    memset(u, 0, sizeof *u);
    u->flash = f;
    u->boot = b;
    u->verify = v;
    u->now_ms = now_ms;
    u->state = UPD_IDLE;
}

const char *upd_state_name(upd_state_t s)
{
    static const char *const n[] = {"idle",      "prog_session", "erasing",  "erased", "receiving",
                                    "received",  "verified",     "ready",    "aborted"};
    return (unsigned)s < sizeof n / sizeof n[0] ? n[s] : "?";
}

void upd_abort(upd_ctx_t *u)
{
    if (u->state != UPD_IDLE && u->state != UPD_PROG_SESSION && u->state != UPD_READY) {
        (void)u->boot->mark_empty(u->boot->ctx, u->slot); /* slot invalid */
    }
    set_state(u, UPD_ABORTED);
    set_state(u, UPD_IDLE);
}

int upd_session_change(upd_ctx_t *u, uint8_t from, uint8_t to)
{
    (void)from;
    if (to == UDS_SESSION_PROGRAMMING) {
        upd_boot_info_t bi;
        if (u->boot->read(u->boot->ctx, &bi) != 0) {
            return NRC(UDS_NRC_CONDITIONS_NOT_CORRECT);
        }
        if (bi.trial_unconfirmed || !bi.lib_version_ok) {
            return NRC(UDS_NRC_CONDITIONS_NOT_CORRECT); /* FW-UPD-02, ADR-006 */
        }
        u->slot = (uint8_t)(bi.active_slot ^ 1u);
        u->slot_base = u->slot == 0u ? UPD_SLOT_A_BASE : UPD_SLOT_B_BASE;
        set_state(u, UPD_PROG_SESSION);
        return 0;
    }
    if (u->state != UPD_IDLE && u->state != UPD_READY) {
        upd_abort(u); /* leaving programming mid-update (S3 timeout included) */
    }
    if (u->state == UPD_READY && to != UDS_SESSION_PROGRAMMING) {
        return 0; /* trial requested: keep READY until the reset */
    }
    set_state(u, UPD_IDLE);
    return 0;
}

int upd_erase_start(upd_ctx_t *u)
{
    if (u->state != UPD_PROG_SESSION && u->state != UPD_ERASED) {
        return NRC(UDS_NRC_REQUEST_SEQUENCE_ERROR);
    }
    int rc = u->boot->mark_empty(u->boot->ctx, u->slot);
    if (rc != 0) {
        /* -2: the boot state refuses (no valid record, e.g. a node never
         * provisioned by the bootloader): conditions, not a flash failure */
        return rc == -2 ? NRC(UDS_NRC_CONDITIONS_NOT_CORRECT)
                        : NRC(UDS_NRC_GENERAL_PROGRAMMING_FAILURE);
    }
    u->erase_next = 0;
    set_state(u, UPD_ERASING); /* NODE_STATUS UPDATE_ERASE, supervisor window */
    return UDS_PENDING;
}

int upd_erase_step(upd_ctx_t *u)
{
    if (u->state != UPD_ERASING) {
        return NRC(UDS_NRC_REQUEST_SEQUENCE_ERROR);
    }
    uint32_t t0 = u->now_ms();
    uint32_t addr = u->slot_base + (uint32_t)u->erase_next * UPD_SECTOR_SIZE;
    if (u->flash->erase_sector(u->flash->ctx, addr) != 0) {
        upd_abort(u);
        return NRC(UDS_NRC_GENERAL_PROGRAMMING_FAILURE);
    }
    u->erase_ms[u->erase_next] = u->now_ms() - t0; /* FW-UPD-03: logged per sector */
    if (++u->erase_next < UPD_SECTORS_PER_SLOT) {
        return UDS_PENDING;
    }
    set_state(u, UPD_ERASED);
    return 0;
}

int upd_request_download(upd_ctx_t *u, uint8_t alfid, uint32_t addr, uint32_t size,
                         uint16_t *max_block)
{
    if (u->state != UPD_ERASED) {
        return NRC(UDS_NRC_CONDITIONS_NOT_CORRECT);
    }
    if (alfid != UDS_DL_ALFID || addr != u->slot_base || size == 0u || size > UPD_SLOT_SIZE) {
        return NRC(UDS_NRC_REQUEST_OUT_OF_RANGE); /* FW-UPD-01 */
    }
    u->announced = size;
    u->received = 0;
    u->next_bsc = 1u;
    u->blocks = 0;
    u->repeats = 0;
    u->verify->hash_init(u->verify->ctx);
    *max_block = UDS_DL_MAX_BLOCK; /* 2048 data bytes + SID + counter (FW-UPD-04) */
    set_state(u, UPD_RECEIVING);
    return 0;
}

int upd_transfer_data(upd_ctx_t *u, uint8_t bsc, const uint8_t *data, uint16_t len)
{
    if (u->state != UPD_RECEIVING) {
        return NRC(UDS_NRC_REQUEST_SEQUENCE_ERROR);
    }
    if (bsc == (uint8_t)(u->next_bsc - 1u) && u->blocks > 0u) {
        u->repeats++; /* the tester repeated the last block: ack, do not program */
        return 0;
    }
    if (bsc != u->next_bsc) {
        return NRC(UDS_NRC_WRONG_BLOCK_SEQUENCE_COUNTER); /* FW-UPD-05 */
    }
    if (len == 0u || len > UPD_BLOCK_DATA || u->received + len > u->announced) {
        return NRC(UDS_NRC_TRANSFER_DATA_SUSPENDED);
    }
    uint32_t addr = u->slot_base + u->received;
    /* static: a 2 KB stack buffer would nearly fill the caller's stack (found
     * by -Wframe-larger-than=256 in the firmware build) */
    static uint8_t back[UPD_BLOCK_DATA];
    if (u->flash->program(u->flash->ctx, addr, data, len) != 0 ||
        u->flash->read(u->flash->ctx, addr, back, len) != 0 || memcmp(back, data, len) != 0) {
        upd_abort(u); /* FW-UPD-06: program or compare failure invalidates the slot */
        return NRC(UDS_NRC_GENERAL_PROGRAMMING_FAILURE);
    }
    u->verify->hash_update(u->verify->ctx, data, len);
    u->received += len;
    u->next_bsc = (uint8_t)(u->next_bsc + 1u); /* 0xFF wraps to 0x00 */
    u->blocks++;
    return 0;
}

int upd_transfer_exit(upd_ctx_t *u)
{
    if (u->state != UPD_RECEIVING || u->received != u->announced) {
        return NRC(UDS_NRC_REQUEST_SEQUENCE_ERROR); /* FW-UPD-07 */
    }
    u->verify->hash_final(u->verify->ctx, u->digest);
    set_state(u, UPD_RECEIVED);
    return 0;
}

int upd_check(upd_ctx_t *u, uint8_t *status)
{
    if (u->state != UPD_RECEIVED) {
        return NRC(UDS_NRC_REQUEST_SEQUENCE_ERROR);
    }
    upd_boot_info_t bi;
    upd_image_info_t info;
    memset(&info, 0, sizeof info);
    uint8_t st = u->verify->check(u->verify->ctx, u->slot_base, u->received, u->digest, &info);
    if (st == UPD_CHECK_OK) {
        if (u->boot->read(u->boot->ctx, &bi) != 0 || !bi.lib_version_ok) {
            st = UPD_CHECK_LIBVER;
        } else if (info.security_counter < bi.security_floor) {
            st = UPD_CHECK_COUNTER; /* FW-UPD-08: never below the device floor */
        }
    }
    u->last_check = st;
    *status = st;
    if (st != UPD_CHECK_OK) {
        upd_abort(u);
        return 1;
    }
    set_state(u, UPD_VERIFIED);
    /* FW-UPD-09: only now ask for the trial: repo 2 marks the slot PENDING,
     * and the bootloader trial-boots it on the next reset. */
    if (u->boot->mark_pending(u->boot->ctx, u->slot, info.digest, info.version) != 0) {
        *status = UPD_CHECK_LIBVER;
        upd_abort(u);
        return 1;
    }
    set_state(u, UPD_READY);
    return 1;
}
