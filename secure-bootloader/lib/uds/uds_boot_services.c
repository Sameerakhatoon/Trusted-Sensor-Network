/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The programming services of the bootloader, exactly as docs/uds-contract.md.
 * The order inside each handler is: length (already checked against the
 * minimum by the dispatcher, exact lengths here), format, sequence, then
 * conditions (voltage, slot state), then the action.
 */
#include <string.h>

#include "crc32.h"
#include "ed25519_port.h"
#include "tsn_layout.h"
#include "uds_boot.h"
#include "uds_nrc.h"

#define SID_SESSION   0x10u
#define SID_RESET     0x11u
#define SID_RDBI      0x22u
#define SID_SECURITY  0x27u
#define SID_ROUTINE   0x31u
#define SID_DOWNLOAD  0x34u
#define SID_TRANSFER  0x36u
#define SID_EXIT      0x37u
#define SID_TESTER    0x3Eu

#define SA_MAX_ATTEMPTS 3u
#define SA_DELAY_MS     10000u
#define RESET_DELAY_MS  10u

static uds_boot_t *B(const uds_ctx_t *c)
{
    return (uds_boot_t *)c->app;
}

static uint32_t rd32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void wr32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static int slot_of(uint32_t addr)
{
    int s = -1;
    if (addr == TSN_SLOT_A_BASE) {
        s = (int)TSN_SLOT_A;
    } else if (addr == TSN_SLOT_B_BASE) {
        s = (int)TSN_SLOT_B;
    } else if (addr == TSN_GOLDEN_BASE) {
        s = (int)TSN_SLOT_GOLDEN;
    } else {
        s = -1;
    }
    return s;
}

static bool vdd_ok(const uds_boot_t *b)
{
    return (b->be->vdd_mv == NULL) || (b->be->vdd_mv(b->be->ctx) >= UDS_VDD_MIN_MV);
}

static void abort_transfer(uds_boot_t *b)
{
    b->dl_active = false;
    b->xfer_done = false;
}

void uds_boot_init(uds_boot_t *b, const uds_boot_backend_t *be)
{
    (void)memset(b, 0, sizeof(*b));
    b->be = be;
}

uint8_t uds_boot_mode(const uds_ctx_t *c)
{
    return (c->session == UDS_SESSION_PROGRAMMING) ? FD10_PROGRAMMING : FD10_RECOVERY;
}

void uds_boot_on_session(uds_ctx_t *c, uint8_t session)
{
    uds_boot_t *b = B(c);
    (void)session;
    abort_transfer(b);
    (void)memset(b->erased, 0, sizeof(b->erased));
    b->seed_valid = false;
}

/* Full verification of a slot under the current floors. */
static uint8_t verify_slot(uds_boot_t *b, uint8_t slot, verify_ctx_t vctx, image_info_t *info)
{
    bs_state_t st;
    verify_policy_t pol = b->be->base_policy;
    uint8_t reason = RSN_FLASH;
    (void)bs_read(&st);
    pol.app_floor = (st.sec_floor > pol.app_floor) ? st.sec_floor : pol.app_floor;
    pol.golden_floor = (st.golden_sec_floor > pol.golden_floor) ? st.golden_sec_floor
                                                                 : pol.golden_floor;
    pol.key_serial_floor = (st.key_serial_floor > pol.key_serial_floor) ? st.key_serial_floor
                                                                        : pol.key_serial_floor;
    pol.root_revoked_mask = (uint8_t)(pol.root_revoked_mask | st.root_revoked_mask);
    uint32_t base = tsn_slot_base(slot);
    uint32_t rc = image_verify(b->be->map(b->be->ctx, base), base, tsn_slot_size(slot), slot, vctx,
                               &pol, info, &reason);
    if ((rc != FIH_SUCCESS) && (reason == RSN_OK)) {
        reason = RSN_IMG_SIG;
    }
    return reason;
}

/* ---- 0x10 DiagnosticSessionControl --------------------------------------- */

static int h_session(uds_ctx_t *c, const uint8_t *req, size_t len, uint8_t *rsp, bool resume)
{
    uds_boot_t *b = B(c);
    uint8_t s = (uint8_t)(req[1] & 0x7Fu);
    (void)resume;
    if (len != 2u) {
        return UDS_NRC(NRC_INCORRECT_LENGTH);
    }
    if ((s != UDS_SESSION_DEFAULT) && (s != UDS_SESSION_PROGRAMMING) &&
        (s != UDS_SESSION_EXTENDED)) {
        return UDS_NRC(NRC_SUBFUNCTION_NOT_SUPPORTED);
    }
    if ((s == UDS_SESSION_PROGRAMMING) && b->be->base_policy.production && b->be->prot_mismatch) {
        return UDS_NRC(NRC_CONDITIONS_NOT_CORRECT);
    }
    if (s != c->session) {
        uds_boot_on_session(c, s);
        c->security_unlocked = false;
    }
    c->session = s;
    rsp[0] = 0x50u;
    rsp[1] = s;
    rsp[2] = (uint8_t)(UDS_P2_MS >> 8);
    rsp[3] = (uint8_t)UDS_P2_MS;
    rsp[4] = (uint8_t)((UDS_P2STAR_MS / 10u) >> 8);
    rsp[5] = (uint8_t)(UDS_P2STAR_MS / 10u);
    return 6;
}

/* ---- 0x11 ECUReset -------------------------------------------------------- */

static int h_reset(uds_ctx_t *c, const uint8_t *req, size_t len, uint8_t *rsp, bool resume)
{
    uds_boot_t *b = B(c);
    (void)resume;
    if (len != 2u) {
        return UDS_NRC(NRC_INCORRECT_LENGTH);
    }
    if ((req[1] & 0x7Fu) != 0x01u) {
        return UDS_NRC(NRC_SUBFUNCTION_NOT_SUPPORTED);
    }
    b->reset_pending = true; /* SB-UDS-13: after the response is out */
    b->reset_at = uds_now(c) + RESET_DELAY_MS;
    rsp[0] = 0x51u;
    rsp[1] = 0x01u;
    return 2;
}

void uds_boot_tick(uds_ctx_t *c)
{
    uds_boot_t *b = B(c);
    if (b->reset_pending) {
        bool idle = (b->be->tx_idle == NULL) || b->be->tx_idle(b->be->ctx);
        if (idle || ((int32_t)(uds_now(c) - b->reset_at) >= 0)) {
            b->reset_pending = false;
            if (b->be->reset != NULL) {
                b->be->reset(b->be->ctx);
            }
        }
    }
}

/* ---- 0x22 ReadDataByIdentifier ------------------------------------------- */

static int h_rdbi(uds_ctx_t *c, const uint8_t *req, size_t len, uint8_t *rsp, bool resume)
{
    (void)resume;
    if (len != 3u) {
        return UDS_NRC(NRC_INCORRECT_LENGTH);
    }
    uint16_t did = (uint16_t)(((uint16_t)req[1] << 8) | req[2]);
    int n = uds_did_read(c, did, &rsp[3], UDS_MAX_PDU - 3u);
    if (n < 0) {
        return UDS_NRC(NRC_REQUEST_OUT_OF_RANGE);
    }
    rsp[0] = 0x62u;
    rsp[1] = req[1];
    rsp[2] = req[2];
    return 3 + n;
}

/* ---- 0x3E TesterPresent --------------------------------------------------- */

static int h_tester(uds_ctx_t *c, const uint8_t *req, size_t len, uint8_t *rsp, bool resume)
{
    (void)c;
    (void)resume;
    if (len != 2u) {
        return UDS_NRC(NRC_INCORRECT_LENGTH);
    }
    if ((req[1] & 0x7Fu) != 0x00u) {
        return UDS_NRC(NRC_SUBFUNCTION_NOT_SUPPORTED);
    }
    rsp[0] = 0x7Eu;
    rsp[1] = 0x00u;
    return 2;
}

/* ---- 0x27 SecurityAccess (optional) -------------------------------------- */

#if defined(TSN_SECURITY_ACCESS) && (TSN_SECURITY_ACCESS == 1)
static int h_security(uds_ctx_t *c, const uint8_t *req, size_t len, uint8_t *rsp, bool resume)
{
    uds_boot_t *b = B(c);
    uint8_t sub = req[1];
    (void)resume;
    if (b->sa_locked && ((int32_t)(uds_now(c) - b->sa_locked_until) < 0)) {
        return UDS_NRC(NRC_TIME_DELAY_NOT_EXPIRED);
    }
    b->sa_locked = false;
    if (sub == 0x01u) {
        if (len != 2u) {
            return UDS_NRC(NRC_INCORRECT_LENGTH);
        }
        b->be->rng(b->be->ctx, b->seed, sizeof(b->seed));
        b->seed_valid = true;
        rsp[0] = 0x67u;
        rsp[1] = 0x01u;
        (void)memcpy(&rsp[2], b->seed, sizeof(b->seed));
        return 18;
    }
    if (sub == 0x02u) {
        keycert_t kc;
        uint8_t msg[7u + 12u + 16u];
        if (len != (2u + KCRT_SIZE + 64u)) {
            return UDS_NRC(NRC_INCORRECT_LENGTH);
        }
        if (!b->seed_valid) {
            return UDS_NRC(NRC_REQUEST_SEQUENCE_ERROR);
        }
        b->seed_valid = false;
        bool ok = (keycert_parse(&req[2], &kc) == RSN_OK);
        if (ok) {
            bs_state_t st;
            verify_policy_t pol = b->be->base_policy;
            (void)bs_read(&st);
            pol.key_serial_floor = st.key_serial_floor;
            pol.root_revoked_mask = (uint8_t)(pol.root_revoked_mask | st.root_revoked_mask);
            ok = (keycert_check(&kc, KCRT_USAGE_DIAG, &pol) == RSN_OK);
        }
        if (ok) {
            (void)memcpy(msg, CTX_SA, 7u);
            (void)memcpy(&msg[7], b->be->uid, 12u);
            (void)memcpy(&msg[19], b->seed, 16u);
            ok = (ed25519_verify(&req[2u + KCRT_SIZE], kc.public_key, msg, sizeof(msg)) ==
                  FIH_SUCCESS);
        }
        if (!ok) {
            b->sa_attempts++;
            if (b->sa_attempts >= SA_MAX_ATTEMPTS) {
                b->sa_attempts = 0u;
                b->sa_locked = true;
                b->sa_locked_until = uds_now(c) + SA_DELAY_MS;
                return UDS_NRC(NRC_EXCEEDED_ATTEMPTS);
            }
            return UDS_NRC(NRC_INVALID_KEY);
        }
        b->sa_attempts = 0u;
        c->security_unlocked = true;
        rsp[0] = 0x67u;
        rsp[1] = 0x02u;
        return 2;
    }
    return UDS_NRC(NRC_SUBFUNCTION_NOT_SUPPORTED);
}
#define SEC_REQUIRED 1u
#else
#define SEC_REQUIRED 0u
#endif

/* ---- 0x31 RoutineControl -------------------------------------------------- */

static int erase_step(uds_ctx_t *c, uint8_t *rsp)
{
    uds_boot_t *b = B(c);
    uint32_t base = tsn_slot_base(b->erase_slot);
    uint32_t size = tsn_slot_size(b->erase_slot);
    uint32_t sector = base + ((uint32_t)b->erase_next * 0x20000u);
    if (sector >= (base + size)) {
        b->erased[b->erase_slot] = true;
        rsp[0] = 0x71u;
        rsp[1] = 0x01u;
        rsp[2] = 0xFFu;
        rsp[3] = 0x00u;
        rsp[4] = 0x00u;
        return 5;
    }
    if (b->erase_next > 0u) {
        uds_send_pending(c, SID_ROUTINE); /* before every sector (1 to 2 s each) */
    }
    if (b->be->kick != NULL) {
        b->be->kick(b->be->ctx); /* SB-WDG-01: before each sector erase */
    }
    if (b->be->flash->erase_sector(b->be->flash->ctx, sector) != 0) {
        return UDS_NRC(NRC_GENERAL_PROGRAMMING_FAILURE);
    }
    b->erase_next++;
    return UDS_PENDING;
}

static int routine_erase(uds_ctx_t *c, const uint8_t *req, size_t len)
{
    uds_boot_t *b = B(c);
    bs_state_t st;
    image_info_t info;
    if (len != 13u) {
        return UDS_NRC(NRC_INCORRECT_LENGTH);
    }
    if (req[4] != 0x44u) {
        return UDS_NRC(NRC_REQUEST_OUT_OF_RANGE);
    }
    int slot = slot_of(rd32be(&req[5]));
    if ((slot < 0) || (rd32be(&req[9]) != tsn_slot_size((uint8_t)slot))) {
        return UDS_NRC(NRC_REQUEST_OUT_OF_RANGE);
    }
    if (slot == (int)TSN_SLOT_GOLDEN) {
        /* SB-UDS-12, SB-REC-02: golden only with SecurityAccess built in
         * and unlocked; the GOLDEN usage is enforced at 0xFF01. */
        if ((SEC_REQUIRED == 0u) || !c->security_unlocked) {
            return UDS_NRC(NRC_SECURITY_ACCESS_DENIED);
        }
    }
    if (!vdd_ok(b)) {
        return UDS_NRC(NRC_VOLTAGE_TOO_LOW);
    }
    (void)bs_read(&st);
    bs_state_t next = st;
    if (!st.valid) {
        bs_default_state(&next);
        next.valid = true;
    }
    if ((slot <= (int)TSN_SLOT_B) && (st.active_slot == (uint8_t)slot) &&
        (st.state[slot] == BS_ST_CONFIRMED)) {
        uint8_t other = (uint8_t)(1u - (uint8_t)slot);
        if ((st.state[other] != BS_ST_CONFIRMED) ||
            (verify_slot(b, other, VERIFY_AT_BOOT, &info) != RSN_OK)) {
            return UDS_NRC(NRC_CONDITIONS_NOT_CORRECT); /* the last valid image */
        }
        next.active_slot = other;
    }
    /* T10: record EMPTY before the erase, so a cut leaves nothing bootable
     * pointing at a half-erased slot. */
    if (slot <= (int)TSN_SLOT_B) {
        next.state[slot] = BS_ST_EMPTY;
        (void)memset(next.digest_prefix[slot], 0xFF, 8u);
        next.version[slot] = 0xFFFFFFFFu;
        if (next.trial_slot == (uint8_t)slot) {
            next.trial_slot = TSN_SLOT_NONE;
            next.trial_attempts = 0u;
            next.flags = (uint8_t)(next.flags & (uint8_t)~BS_FLAG_CONFIRM_REQ);
        }
    } else {
        next.state[2] = BS_ST_BAD;
        if (next.active_slot == TSN_SLOT_GOLDEN) {
            next.active_slot = TSN_SLOT_NONE;
        }
    }
    if (bs_boot_transition(&next, BS_EV_ERASE, 0u) != BS_OK) {
        return UDS_NRC(NRC_GENERAL_PROGRAMMING_FAILURE);
    }
    abort_transfer(b);
    b->erased[slot] = false;
    b->erase_slot = (uint8_t)slot;
    b->erase_next = 0u;
    return UDS_PENDING; /* 0x78 goes out before the first 1 to 2 s erase */
}

static int routine_check(uds_ctx_t *c, size_t len, uint8_t *rsp, bool resume)
{
    uds_boot_t *b = B(c);
    image_info_t info;
    if (len != 4u) {
        return UDS_NRC(NRC_INCORRECT_LENGTH);
    }
    if (!b->xfer_done) {
        return UDS_NRC(NRC_REQUEST_SEQUENCE_ERROR);
    }
    if (!resume) {
        return UDS_PENDING; /* verification takes longer than P2 */
    }
    uint8_t slot = b->xfer_slot;
    uint32_t t0 = uds_now(c);
    uint8_t r = verify_slot(b, slot, VERIFY_AT_INSTALL, &info);
    b->last_verify_us = (uds_now(c) - t0) * 1000u;
    if (r == RSN_OK) {
        bs_state_t st;
        (void)bs_read(&st);
        if (!st.valid) {
            bs_default_state(&st);
            st.valid = true;
        }
        if (slot <= TSN_SLOT_B) {
            st.state[slot] = BS_ST_PENDING; /* T1, by the bootloader */
            (void)memcpy(st.digest_prefix[slot], info.digest, 8u);
            st.version[slot] = info.version;
        } else {
            /* The golden image does not trial; its own counter domain is
             * committed here. */
            st.state[2] = BS_ST_CONFIRMED;
            st.golden_sec_floor =
                (info.sec_counter > st.golden_sec_floor) ? info.sec_counter : st.golden_sec_floor;
        }
        if (bs_boot_transition(&st, BS_EV_INSTALL, RSN_OK) != BS_OK) {
            r = RSN_FLASH;
        }
    }
    b->xfer_done = false;
    rsp[0] = 0x71u;
    rsp[1] = 0x01u;
    rsp[2] = 0xFFu;
    rsp[3] = 0x01u;
    rsp[4] = r; /* SB-UDS-11: the reason code of s6.8.4 */
    return 5;
}

static int h_routine(uds_ctx_t *c, const uint8_t *req, size_t len, uint8_t *rsp, bool resume)
{
    uint16_t rid = (uint16_t)(((uint16_t)req[2] << 8) | req[3]);
    if ((rid != UDS_RID_ERASE) && (rid != UDS_RID_CHECK)) {
        return UDS_NRC(NRC_REQUEST_OUT_OF_RANGE);
    }
    if (req[1] != 0x01u) {
        return UDS_NRC(NRC_SUBFUNCTION_NOT_SUPPORTED); /* only startRoutine */
    }
    if (rid == UDS_RID_ERASE) {
#if SEC_REQUIRED
        if (!c->security_unlocked) {
            return UDS_NRC(NRC_SECURITY_ACCESS_DENIED); /* SB-UDS-07 */
        }
#endif
        return resume ? erase_step(c, rsp) : routine_erase(c, req, len);
    }
    return routine_check(c, len, rsp, resume);
}

/* ---- 0x34, 0x36, 0x37 ----------------------------------------------------- */

static int h_download(uds_ctx_t *c, const uint8_t *req, size_t len, uint8_t *rsp, bool resume)
{
    uds_boot_t *b = B(c);
    (void)resume;
    if (len != 11u) {
        return UDS_NRC(NRC_INCORRECT_LENGTH);
    }
    if ((req[1] != 0x00u) || (req[2] != 0x44u)) {
        return UDS_NRC(NRC_REQUEST_OUT_OF_RANGE);
    }
    int slot = slot_of(rd32be(&req[3]));
    uint32_t size = rd32be(&req[7]);
    if ((slot < 0) || (size == 0u) || (size > tsn_slot_size((uint8_t)slot))) {
        return UDS_NRC(NRC_REQUEST_OUT_OF_RANGE);
    }
    if (!b->erased[slot]) {
        bs_state_t st;
        (void)bs_read(&st);
        if ((slot <= (int)TSN_SLOT_B) && (st.active_slot == (uint8_t)slot) &&
            (st.state[slot] == BS_ST_CONFIRMED)) {
            return UDS_NRC(NRC_UPLOAD_DOWNLOAD_NOT_ACCEPTED); /* the only valid slot */
        }
        return UDS_NRC(NRC_CONDITIONS_NOT_CORRECT); /* not erased in this session */
    }
    b->dl_active = true;
    b->dl_slot = (uint8_t)slot;
    b->dl_size = size;
    b->dl_received = 0u;
    b->dl_expect = 0x01u;
    b->dl_have_last = false;
    b->dl_crc = CRC32_INIT;
    b->xfer_done = false;
    b->erased[slot] = false; /* one download per erase */
    rsp[0] = 0x74u;
    rsp[1] = 0x20u;
    rsp[2] = (uint8_t)((UDS_MAX_BLOCK + 2u) >> 8); /* 1,026: SID and counter included */
    rsp[3] = (uint8_t)(UDS_MAX_BLOCK + 2u);
    return 4;
}

static int h_transfer(uds_ctx_t *c, const uint8_t *req, size_t len, uint8_t *rsp, bool resume)
{
    uds_boot_t *b = B(c);
    uint32_t words[UDS_MAX_BLOCK / 4u];
    (void)resume;
    if (len > (UDS_MAX_BLOCK + 2u)) {
        return UDS_NRC(NRC_INCORRECT_LENGTH);
    }
    if (!b->dl_active) {
        return UDS_NRC(NRC_REQUEST_SEQUENCE_ERROR);
    }
    uint8_t bsc = req[1];
    size_t n = len - 2u;
    rsp[0] = 0x76u;
    rsp[1] = bsc;
    if (b->dl_have_last && (bsc == b->dl_last)) {
        return 2; /* SB-UDS-09: a repeat is acknowledged, not reprogrammed */
    }
    if (bsc != b->dl_expect) {
        return UDS_NRC(NRC_WRONG_BLOCK_SEQUENCE_COUNTER);
    }
    if ((n == 0u) || ((b->dl_received + n) > b->dl_size)) {
        return UDS_NRC(NRC_TRANSFER_DATA_SUSPENDED);
    }
    bool last = ((b->dl_received + n) == b->dl_size);
    if (((n & 3u) != 0u) && !last) {
        return UDS_NRC(NRC_INCORRECT_LENGTH); /* whole words except the final block */
    }
    if (!vdd_ok(b)) {
        return UDS_NRC(NRC_VOLTAGE_TOO_LOW);
    }
    (void)memset(words, 0xFF, sizeof(words));
    (void)memcpy(words, &req[2], n);
    uint32_t addr = tsn_slot_base(b->dl_slot) + b->dl_received;
    size_t nw = (n + 3u) / 4u;
    if (b->be->flash->program_words(b->be->flash->ctx, addr, words, nw) != 0) {
        return UDS_NRC(NRC_GENERAL_PROGRAMMING_FAILURE);
    }
    if (memcmp(b->be->map(b->be->ctx, addr), &req[2], n) != 0) {
        return UDS_NRC(NRC_GENERAL_PROGRAMMING_FAILURE); /* read-back */
    }
    b->dl_crc = crc32_update(b->dl_crc, &req[2], n);
    b->dl_received += (uint32_t)n;
    b->dl_last = bsc;
    b->dl_have_last = true;
    b->dl_expect = (uint8_t)(bsc + 1u); /* wraps 0xFF -> 0x00 */
    return 2;
}

static int h_exit(uds_ctx_t *c, const uint8_t *req, size_t len, uint8_t *rsp, bool resume)
{
    uds_boot_t *b = B(c);
    (void)req;
    (void)resume;
    if (len != 1u) {
        return UDS_NRC(NRC_INCORRECT_LENGTH);
    }
    if (!b->dl_active) {
        return UDS_NRC(NRC_REQUEST_SEQUENCE_ERROR);
    }
    b->dl_active = false;
    b->xfer_done = (b->dl_received == b->dl_size);
    b->xfer_slot = b->dl_slot;
    rsp[0] = 0x77u;
    wr32be(&rsp[1], ~b->dl_crc); /* SB-UDS-10 */
    return 5;
}

#define PROG UDS_SESS_MASK_PROG
#define ALL  UDS_SESS_MASK_ALL

const uds_service_t uds_boot_services[] = {
    {SID_SESSION, 2u, ALL, 0u, 1u, h_session},
    {SID_RESET, 2u, ALL, 0u, 1u, h_reset},
    {SID_RDBI, 3u, ALL, 0u, 0u, h_rdbi},
#if SEC_REQUIRED
    {SID_SECURITY, 2u, PROG | UDS_SESS_MASK_EXT, 0u, 0u, h_security},
#endif
    {SID_ROUTINE, 4u, PROG, 0u, 0u, h_routine},
    {SID_DOWNLOAD, 11u, PROG, (uint8_t)SEC_REQUIRED, 0u, h_download},
    {SID_TRANSFER, 2u, PROG, 0u, 0u, h_transfer},
    {SID_EXIT, 1u, PROG, 0u, 0u, h_exit},
    {SID_TESTER, 2u, ALL, 0u, 1u, h_tester},
};
const size_t uds_boot_services_n = sizeof(uds_boot_services) / sizeof(uds_boot_services[0]);
