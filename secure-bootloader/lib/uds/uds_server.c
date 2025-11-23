/* SPDX-License-Identifier: Apache-2.0 */
#include "uds_server.h"

#include <string.h>

#include "uds_nrc.h"

uint32_t uds_now(const uds_ctx_t *c)
{
    return c->p->now_ms(c->p->ctx);
}

void uds_init(uds_ctx_t *c, const uds_service_t *table, size_t n, const uds_platform_t *p,
              void *app)
{
    (void)memset(c, 0, sizeof(*c));
    c->table = table;
    c->n = n;
    c->p = p;
    c->app = app;
    c->session = UDS_SESSION_DEFAULT;
    c->last_request_ms = uds_now(c);
}

static void send_nrc(uds_ctx_t *c, uds_link_t link, uint8_t sid, uint8_t nrc)
{
    uint8_t r[3] = {0x7Fu, sid, nrc};
    c->stats_nrc++;
    (void)c->p->send(c->p->ctx, link, r, sizeof(r));
}

void uds_send_pending(uds_ctx_t *c, uint8_t sid)
{
    send_nrc(c, c->link, sid, NRC_RESPONSE_PENDING);
    c->stats_nrc--; /* 0x78 is not a failure */
    c->last_78_ms = uds_now(c);
}

static uint8_t session_mask(uint8_t s)
{
    uint8_t m = UDS_SESS_MASK_DEFAULT;
    if (s == UDS_SESSION_PROGRAMMING) {
        m = UDS_SESS_MASK_PROG;
    } else if (s == UDS_SESSION_EXTENDED) {
        m = UDS_SESS_MASK_EXT;
    } else {
        m = UDS_SESS_MASK_DEFAULT;
    }
    return m;
}

/* Run a handler and deliver its result. */
static void run(uds_ctx_t *c, const uds_service_t *svc, const uint8_t *req, size_t len,
                bool resume, bool suppress)
{
    int r = svc->handler(c, req, len, c->rsp, resume);
    if (r == UDS_PENDING) {
        if (!resume) {
            (void)memcpy(c->pend_req, req, len);
            c->pend_len = len;
            c->pend_svc = svc;
            c->pend_link = c->link;
            c->pending = true;
            uds_send_pending(c, svc->sid);
        }
        return;
    }
    c->pending = false;
    if (r < 0) {
        send_nrc(c, c->link, svc->sid, (uint8_t)(-r));
    } else if ((r > 0) && !suppress) {
        (void)c->p->send(c->p->ctx, c->link, c->rsp, (size_t)r);
    } else {
        /* suppressPosRspMsgIndicationBit set, or nothing to send */
    }
}

void uds_on_request(uds_ctx_t *c, const uint8_t *req, size_t len, uds_link_t link,
                    bool functional)
{
    const uds_service_t *svc = NULL;
    if ((len == 0u) || (len > UDS_MAX_PDU)) {
        return;
    }
    c->stats_requests++;
    c->link = link;
    c->last_request_ms = uds_now(c);
    if (c->pending) {
        /* Busy with a long operation: ISO 14229 testers wait; answer 0x78. */
        uds_send_pending(c, req[0]);
        return;
    }
    for (size_t i = 0u; i < c->n; i++) {
        if (c->table[i].sid == req[0]) {
            svc = &c->table[i];
            break;
        }
    }
    if (svc == NULL) {
        if (!functional) {
            send_nrc(c, link, req[0], NRC_SERVICE_NOT_SUPPORTED); /* SB-UDS-01 */
        }
        return;
    }
    if (functional && (svc->functional_ok == 0u)) {
        return; /* only 0x10, 0x11, 0x3E are acted on functionally */
    }
    if (len < svc->min_len) {
        send_nrc(c, link, req[0], NRC_INCORRECT_LENGTH); /* SB-UDS-03 */
        return;
    }
    if ((svc->sessions & session_mask(c->session)) == 0u) {
        send_nrc(c, link, req[0], NRC_SERVICE_NOT_IN_SESSION); /* SB-UDS-06 */
        return;
    }
    if ((svc->needs_security != 0u) && !c->security_unlocked) {
        send_nrc(c, link, req[0], NRC_SECURITY_ACCESS_DENIED); /* SB-UDS-07 */
        return;
    }
    /* Sub-function bit 7: suppress the positive response (0x10, 0x11, 0x3E). */
    bool suppress = (svc->functional_ok != 0u) && (len >= 2u) && ((req[1] & 0x80u) != 0u);
    run(c, svc, req, len, false, suppress);
}

void uds_tick(uds_ctx_t *c)
{
    uint32_t t = uds_now(c);
    if (c->pending) {
        c->link = c->pend_link;
        if ((t - c->last_78_ms) >= UDS_PENDING_REPEAT_MS) {
            uds_send_pending(c, c->pend_svc->sid);
        }
        run(c, c->pend_svc, c->pend_req, c->pend_len, true, false);
        return;
    }
    /* S3 server timer (SB-UDS-05). */
    if ((c->session != UDS_SESSION_DEFAULT) && ((t - c->last_request_ms) >= UDS_S3_MS)) {
        c->session = UDS_SESSION_DEFAULT;
        c->security_unlocked = false;
        if (c->p->on_session_change != NULL) {
            c->p->on_session_change(c->p->ctx, UDS_SESSION_DEFAULT);
        }
    }
}
