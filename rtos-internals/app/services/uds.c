/*
 * uds.c - UDS server, application side (ISO 14229-1 summarised from the
 * service definitions; services, NRCs, sessions and timing per spec 6.19
 * and docs/can/uds-application.md).
 */
#include "uds.h"

#include <string.h>

#ifndef UDS_ENABLE_SECURITY
#define UDS_ENABLE_SECURITY 0
#endif

#define S_DEF UDS_SESSION_BIT(UDS_SESSION_DEFAULT)
#define S_PRG UDS_SESSION_BIT(UDS_SESSION_PROGRAMMING)
#define S_EXT UDS_SESSION_BIT(UDS_SESSION_EXTENDED)

typedef int (*handler_t)(uds_server_t *s, const uint8_t *q, uint16_t n, uint8_t *r, uint16_t cap,
                         uint32_t now);

typedef struct {
    uint8_t sid;
    uint8_t min_len;
    uint8_t sessions;
    uint8_t has_sub; /* sub-function byte with the suppress bit */
    handler_t fn;
} entry_t;

static bool after(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

static int nrc_rsp(uint8_t sid, uint8_t code, uint8_t *r)
{
    r[0] = 0x7Fu;
    r[1] = sid;
    r[2] = code;
    return 3;
}

void uds_init(uds_server_t *s, uds_did_read_fn rd, void *did_ctx, const uds_ops_t *ops)
{
    memset(s, 0, sizeof *s);
    s->session = UDS_SESSION_DEFAULT;
    s->read_did = rd;
    s->did_ctx = did_ctx;
    s->ops = ops;
    s->seed = 0x2545F491u;
}

static void set_session(uds_server_t *s, uint8_t to, uint32_t now)
{
    s->session = to;
    s->security_unlocked = false;
    s->s3_running = to != UDS_SESSION_DEFAULT;
    s->s3_deadline = now + UDS_S3_SERVER_MS;
}

/* 0x10 DiagnosticSessionControl (FW-UDS-01) */
static int h_session(uds_server_t *s, const uint8_t *q, uint16_t n, uint8_t *r, uint16_t cap,
                     uint32_t now)
{
    (void)cap;
    uint8_t sub = q[1] & 0x7Fu;
    if (sub != UDS_SESSION_DEFAULT && sub != UDS_SESSION_PROGRAMMING &&
        sub != UDS_SESSION_EXTENDED) {
        return -(int)UDS_NRC_SUBFUNCTION_NOT_SUPPORTED;
    }
    if (n != 2u) {
        return -(int)UDS_NRC_INCORRECT_LENGTH;
    }
    if (UDS_ENABLE_SECURITY && sub == UDS_SESSION_PROGRAMMING && !s->security_unlocked) {
        return -(int)UDS_NRC_SECURITY_ACCESS_DENIED;
    }
    if (s->ops != NULL && s->ops->session_change != NULL) {
        int rc = s->ops->session_change(s->ops->ctx, s->session, sub);
        if (rc < 0) {
            return rc; /* e.g. 0x22: programming refused during an unconfirmed trial */
        }
    }
    set_session(s, sub, now);
    r[0] = 0x50u;
    r[1] = sub;
    r[2] = (uint8_t)(UDS_P2_SERVER_MS >> 8);
    r[3] = (uint8_t)UDS_P2_SERVER_MS;
    r[4] = (uint8_t)((UDS_P2STAR_SERVER_MS / 10u) >> 8); /* P2* in 10 ms units */
    r[5] = (uint8_t)(UDS_P2STAR_SERVER_MS / 10u);
    return 6;
}

/* 0x11 ECUReset (FW-UDS-04): the reset happens after the response is sent. */
static int h_reset(uds_server_t *s, const uint8_t *q, uint16_t n, uint8_t *r, uint16_t cap,
                   uint32_t now)
{
    (void)cap;
    (void)now;
    uint8_t sub = q[1] & 0x7Fu;
    if (sub != UDS_RESET_HARD && sub != UDS_RESET_BOOTLOADER_RECOVERY) {
        return -(int)UDS_NRC_SUBFUNCTION_NOT_SUPPORTED;
    }
    if (n != 2u) {
        return -(int)UDS_NRC_INCORRECT_LENGTH;
    }
    s->reset_kind = sub;
    r[0] = 0x51u;
    r[1] = sub;
    return 2;
}

/* 0x3E TesterPresent (FW-UDS-02) */
static int h_tester(uds_server_t *s, const uint8_t *q, uint16_t n, uint8_t *r, uint16_t cap,
                    uint32_t now)
{
    (void)s;
    (void)cap;
    (void)now;
    if ((q[1] & 0x7Fu) != 0u) {
        return -(int)UDS_NRC_SUBFUNCTION_NOT_SUPPORTED;
    }
    if (n != 2u) {
        return -(int)UDS_NRC_INCORRECT_LENGTH;
    }
    r[0] = 0x7Eu;
    r[1] = 0x00u;
    return 2;
}

/* 0x22 ReadDataByIdentifier, several DIDs per request (FW-UDS-03) */
static int h_read(uds_server_t *s, const uint8_t *q, uint16_t n, uint8_t *r, uint16_t cap,
                  uint32_t now)
{
    (void)now;
    if (((n - 1u) & 1u) != 0u) {
        return -(int)UDS_NRC_INCORRECT_LENGTH;
    }
    uint16_t pos = 1u;
    r[0] = 0x62u;
    for (uint16_t i = 1u; i < n; i += 2u) {
        uint16_t did = (uint16_t)((q[i] << 8) | q[i + 1u]);
        if (pos + 2u > cap) {
            return -0x14; /* responseTooLong */
        }
        r[pos] = q[i];
        r[pos + 1u] = q[i + 1u];
        int len;
        if (did == UDS_DID_ACTIVE_SESSION) {
            if (pos + 3u > cap) {
                return -0x14;
            }
            r[pos + 2u] = s->session;
            len = 1;
        } else if (s->read_did != NULL) {
            len = s->read_did(s->did_ctx, did, &r[pos + 2u], (uint16_t)(cap - pos - 2u));
        } else {
            len = -(int)UDS_NRC_REQUEST_OUT_OF_RANGE;
        }
        if (len < 0) {
            return len;
        }
        pos = (uint16_t)(pos + 2u + (uint16_t)len);
    }
    return pos;
}

/* 0x27 SecurityAccess, optional (FW-UDS-09). The image signature is the
 * security control; this only raises the bar for a casual tester. */
static int h_security(uds_server_t *s, const uint8_t *q, uint16_t n, uint8_t *r, uint16_t cap,
                      uint32_t now)
{
    (void)cap;
    (void)now;
    uint8_t sub = q[1] & 0x7Fu;
    if (sub == 0x01u && n == 2u) {
        s->seed = s->seed * 1664525u + 1013904223u;
        r[0] = 0x67u;
        r[1] = 0x01u;
        r[2] = (uint8_t)(s->seed >> 24);
        r[3] = (uint8_t)(s->seed >> 16);
        r[4] = (uint8_t)(s->seed >> 8);
        r[5] = (uint8_t)s->seed;
        return 6;
    }
    if (sub == 0x02u && n == 6u) {
        uint32_t key =
            ((uint32_t)q[2] << 24) | ((uint32_t)q[3] << 16) | ((uint32_t)q[4] << 8) | q[5];
        uint32_t want = (s->seed ^ 0x5A5AA5A5u) * 0x9E3779B1u;
        if (key != want) {
            return -0x35; /* invalidKey */
        }
        s->security_unlocked = true;
        r[0] = 0x67u;
        r[1] = 0x02u;
        return 2;
    }
    return sub == 0x01u || sub == 0x02u ? -(int)UDS_NRC_INCORRECT_LENGTH
                                        : -(int)UDS_NRC_SUBFUNCTION_NOT_SUPPORTED;
}

/* 0x31 RoutineControl: 0xFF00 and 0xFF01 in programming, 0xF0F0 in extended */
static int h_routine(uds_server_t *s, const uint8_t *q, uint16_t n, uint8_t *r, uint16_t cap,
                     uint32_t now)
{
    (void)now;
    uint8_t sub = q[1] & 0x7Fu;
    uint16_t rid = (uint16_t)((q[2] << 8) | q[3]);
    if (sub < 1u || sub > 3u) {
        return -(int)UDS_NRC_SUBFUNCTION_NOT_SUPPORTED;
    }
    bool prog_rid =
        rid == UDS_RID_ERASE_INACTIVE_SLOT || rid == UDS_RID_CHECK_PROGRAMMING_DEPENDENCIES;
    if (prog_rid && s->session != UDS_SESSION_PROGRAMMING) {
        return -(int)UDS_NRC_SERVICE_NOT_SUPPORTED_IN_SESSION;
    }
    if ((rid == UDS_RID_FAULT_INJECTION || rid == UDS_RID_QUIET_MODE) &&
        s->session != UDS_SESSION_EXTENDED) {
        return -(int)UDS_NRC_SERVICE_NOT_SUPPORTED_IN_SESSION;
    }
    if (s->ops == NULL || s->ops->routine == NULL) {
        return -(int)UDS_NRC_REQUEST_OUT_OF_RANGE;
    }
    r[0] = 0x71u;
    r[1] = sub;
    r[2] = q[2];
    r[3] = q[3];
    s->pending_rid = rid;
    int len = s->ops->routine(s->ops->ctx, sub, rid, &q[4], (uint16_t)(n - 4u), &r[4],
                              (uint16_t)(cap - 4u));
    if (len < 0) {
        return len;
    }
    return 4 + len;
}

/* 0x34 RequestDownload (FW-UPD-01, FW-UPD-04) */
static int h_reqdl(uds_server_t *s, const uint8_t *q, uint16_t n, uint8_t *r, uint16_t cap,
                   uint32_t now)
{
    (void)cap;
    (void)now;
    if (n != 11u) {
        return q[2] != UDS_DL_ALFID ? -(int)UDS_NRC_REQUEST_OUT_OF_RANGE
                                    : -(int)UDS_NRC_INCORRECT_LENGTH;
    }
    if (q[2] != UDS_DL_ALFID) {
        return -(int)UDS_NRC_REQUEST_OUT_OF_RANGE;
    }
    uint32_t addr = ((uint32_t)q[3] << 24) | ((uint32_t)q[4] << 16) | ((uint32_t)q[5] << 8) | q[6];
    uint32_t size = ((uint32_t)q[7] << 24) | ((uint32_t)q[8] << 16) | ((uint32_t)q[9] << 8) | q[10];
    uint16_t max_block = 0;
    int rc = s->ops->request_download(s->ops->ctx, q[2], addr, size, &max_block);
    if (rc < 0) {
        return rc;
    }
    r[0] = 0x74u;
    r[1] = 0x20u; /* lengthFormatIdentifier: 2-byte maxNumberOfBlockLength */
    r[2] = (uint8_t)(max_block >> 8);
    r[3] = (uint8_t)max_block;
    return 4;
}

/* 0x36 TransferData (FW-UPD-05, FW-UPD-06) */
static int h_transfer(uds_server_t *s, const uint8_t *q, uint16_t n, uint8_t *r, uint16_t cap,
                      uint32_t now)
{
    (void)cap;
    (void)now;
    int rc = s->ops->transfer(s->ops->ctx, q[1], &q[2], (uint16_t)(n - 2u));
    if (rc < 0) {
        return rc;
    }
    r[0] = 0x76u;
    r[1] = q[1];
    return 2;
}

/* 0x37 RequestTransferExit (FW-UPD-07) */
static int h_exit(uds_server_t *s, const uint8_t *q, uint16_t n, uint8_t *r, uint16_t cap,
                  uint32_t now)
{
    (void)q;
    (void)cap;
    (void)now;
    if (n != 1u) {
        return -(int)UDS_NRC_INCORRECT_LENGTH;
    }
    int rc = s->ops->transfer_exit(s->ops->ctx);
    if (rc < 0) {
        return rc;
    }
    r[0] = 0x77u;
    return 1;
}

/* One service per line, in SID order. clang-format would pack the rows
 * around the #if, so the table is kept as written. */
/* clang-format off */
static const entry_t table[] = {
    {0x10, 2, UDS_ANY_SESSION, 1, h_session},
    {0x11, 2, UDS_ANY_SESSION, 1, h_reset},
    {0x22, 3, UDS_ANY_SESSION, 0, h_read},
#if UDS_ENABLE_SECURITY
    {0x27, 2, S_EXT | S_PRG, 1, h_security},
#endif
    {0x31, 4, S_EXT | S_PRG, 1, h_routine},
    {0x34, 3, S_PRG, 0, h_reqdl},
    {0x36, 2, S_PRG, 0, h_transfer},
    {0x37, 1, S_PRG, 0, h_exit},
    {0x3E, 2, UDS_ANY_SESSION, 1, h_tester},
};
/* clang-format on */

int uds_handle(uds_server_t *s, const uint8_t *req, uint16_t len, bool functional, uint8_t *rsp,
               uint16_t cap, uint32_t now)
{
    (void)h_security;
    if (len == 0u || cap < 8u) {
        return 0;
    }
    uint8_t sid = req[0];
    s->requests++;
    if (s->session != UDS_SESSION_DEFAULT) {
        s->s3_deadline = now + UDS_S3_SERVER_MS; /* any request keeps the session */
    }
    if (functional && !(sid == 0x3Eu || (sid == 0x10u && len >= 2u && (req[1] & 0x7Fu) == 0x01u))) {
        return 0; /* FW-UDS-08: only these two are accepted functionally */
    }
    const entry_t *e = NULL;
    for (uint32_t i = 0; i < sizeof table / sizeof table[0]; i++) {
        if (table[i].sid == sid) {
            e = &table[i];
            break;
        }
    }
    int rc;
    bool suppress = false;
    if (e == NULL) {
        rc = -(int)UDS_NRC_SERVICE_NOT_SUPPORTED;
    } else if (len < e->min_len) {
        rc = -(int)UDS_NRC_INCORRECT_LENGTH;
    } else if ((e->sessions & UDS_SESSION_BIT(s->session)) == 0u) {
        rc = -(int)UDS_NRC_SERVICE_NOT_SUPPORTED_IN_SESSION;
    } else {
        suppress = e->has_sub != 0u && (req[1] & 0x80u) != 0u;
        rc = e->fn(s, req, len, rsp, cap, now);
    }
    if (rc == UDS_PENDING) {
        s->pending_sid = sid;
        s->nrcs++;
        return nrc_rsp(sid, UDS_NRC_RESPONSE_PENDING, rsp);
    }
    if (rc < 0) {
        uint8_t code = (uint8_t)(-rc);
        s->nrcs++;
        if (functional &&
            (code == UDS_NRC_SERVICE_NOT_SUPPORTED || code == UDS_NRC_SUBFUNCTION_NOT_SUPPORTED ||
             code == UDS_NRC_REQUEST_OUT_OF_RANGE)) {
            return 0;
        }
        return nrc_rsp(sid, code, rsp);
    }
    return suppress ? 0 : rc;
}

int uds_continue(uds_server_t *s, uint8_t *rsp, uint16_t cap, bool *done, uint32_t now)
{
    (void)now;
    *done = true;
    if (s->pending_sid != 0x31u || s->ops == NULL || s->ops->routine_continue == NULL) {
        s->pending_sid = 0;
        return 0;
    }
    int len = s->ops->routine_continue(s->ops->ctx, &rsp[4], (uint16_t)(cap - 4u));
    if (len == UDS_PENDING) {
        *done = false;
        return nrc_rsp(0x31u, UDS_NRC_RESPONSE_PENDING, rsp);
    }
    s->pending_sid = 0;
    if (len < 0) {
        return nrc_rsp(0x31u, (uint8_t)(-len), rsp);
    }
    rsp[0] = 0x71u;
    rsp[1] = 0x01u;
    rsp[2] = (uint8_t)(s->pending_rid >> 8);
    rsp[3] = (uint8_t)s->pending_rid;
    return 4 + len;
}

void uds_tick(uds_server_t *s, uint32_t now)
{
    if (s->s3_running && s->pending_sid == 0u && after(now, s->s3_deadline)) {
        if (s->ops != NULL && s->ops->session_change != NULL) {
            (void)s->ops->session_change(s->ops->ctx, s->session, UDS_SESSION_DEFAULT);
        }
        set_session(s, UDS_SESSION_DEFAULT, now);
    }
}

uint8_t uds_take_reset(uds_server_t *s)
{
    uint8_t k = s->reset_kind;
    s->reset_kind = 0;
    return k;
}
