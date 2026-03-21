/*
 * upd_uds.c - binds the UDS download services and routines to the update
 * agent: RID 0xFF00 erase (pending, one sector per continue), RID 0xFF01
 * check, and the debug-only RID 0xF0F0 fault injection (TA-REL-01).
 */
#include "upd_uds.h"

#include <stddef.h>

#include "can_ids.h"


static int session_change(void *ctx, uint8_t from, uint8_t to)
{
    upd_uds_t *b = ctx;
    return upd_session_change(b->upd, from, to);
}

static int routine(void *ctx, uint8_t sub, uint16_t rid, const uint8_t *opt, uint16_t n,
                   uint8_t *status, uint16_t cap)
{
    upd_uds_t *b = ctx;
    if (rid == UDS_RID_QUIET_MODE && b->quiet != NULL) {
        return quiet_routine(b->quiet, sub, opt, n, status, cap); /* start, stop, results */
    }
    (void)cap;
    if (sub != 0x01u) {
        return -(int)UDS_NRC_SUBFUNCTION_NOT_SUPPORTED; /* start only */
    }
    if (rid == UDS_RID_ERASE_INACTIVE_SLOT) {
        if (n != 0u) {
            return -(int)UDS_NRC_INCORRECT_LENGTH;
        }
        return upd_erase_start(b->upd);
    }
    if (rid == UDS_RID_CHECK_PROGRAMMING_DEPENDENCIES) {
        /* The check hashes the slot and verifies an Ed25519 signature: tens
         * of ms, past P2 (50 ms) in the worst case. Answer 0x78 first and
         * run it on the continue step, like the erase (FW-UDS-06). */
        b->check_pending = true;
        return UDS_PENDING;
    }
    if (rid == UDS_RID_FAULT_INJECTION && b->inject != NULL) {
        if (n != 6u) {
            return -(int)UDS_NRC_INCORRECT_LENGTH;
        }
        uint32_t arg = ((uint32_t)opt[2] << 24) | ((uint32_t)opt[3] << 16) |
                       ((uint32_t)opt[4] << 8) | opt[5];
        int rc = b->inject(opt[0], opt[1], arg);
        if (rc < 0) {
            return -(int)UDS_NRC_REQUEST_OUT_OF_RANGE;
        }
        status[0] = 0;
        return 1;
    }
    return -(int)UDS_NRC_REQUEST_OUT_OF_RANGE;
}

static int routine_continue(void *ctx, uint8_t *status, uint16_t cap)
{
    upd_uds_t *b = ctx;
    (void)cap;
    if (b->check_pending) {
        b->check_pending = false;
        return upd_check(b->upd, status); /* one status byte, or an NRC */
    }
    int rc = upd_erase_step(b->upd);
    return rc; /* UDS_PENDING, 0 (no status bytes) or an NRC */
}

static int request_download(void *ctx, uint8_t alfid, uint32_t addr, uint32_t size,
                            uint16_t *max_block)
{
    upd_uds_t *b = ctx;
    return upd_request_download(b->upd, alfid, addr, size, max_block);
}

static int transfer(void *ctx, uint8_t bsc, const uint8_t *data, uint16_t n)
{
    upd_uds_t *b = ctx;
    return upd_transfer_data(b->upd, bsc, data, n);
}

static int transfer_exit(void *ctx)
{
    upd_uds_t *b = ctx;
    return upd_transfer_exit(b->upd);
}

static void reset(void *ctx, uint8_t kind)
{
    upd_uds_t *b = ctx;
    if (b->reset != NULL) {
        b->reset(kind);
    }
}

void upd_uds_bind(upd_uds_t *b)
{
    b->ops.session_change = session_change;
    b->ops.routine = routine;
    b->ops.routine_continue = routine_continue;
    b->ops.request_download = request_download;
    b->ops.transfer = transfer;
    b->ops.transfer_exit = transfer_exit;
    b->ops.reset = reset;
    b->ops.ctx = b;
}
