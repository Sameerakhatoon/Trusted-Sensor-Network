/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Table-driven UDS server (spec s6.13.6). The dispatcher checks length,
 * session and security before any handler runs, so a handler cannot
 * forget them (SB-UDS-03, -06, -07). A handler that may take longer than
 * P2 returns UDS_PENDING: the server sends 7F <SID> 78 and calls the
 * handler again from uds_tick() until it finishes (SB-UDS-04).
 *
 * The same server serves the CAN and UART links (ADR-09); a response goes
 * back on the link the request came from.
 */
#ifndef TSN_UDS_SERVER_H
#define TSN_UDS_SERVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UDS_MAX_PDU 1100u

#define UDS_SESSION_DEFAULT     0x01u
#define UDS_SESSION_PROGRAMMING 0x02u
#define UDS_SESSION_EXTENDED    0x03u

#define UDS_SESS_MASK_DEFAULT   0x01u
#define UDS_SESS_MASK_PROG      0x02u
#define UDS_SESS_MASK_EXT       0x04u
#define UDS_SESS_MASK_ALL       0x07u

#define UDS_P2_MS        50u
#define UDS_P2STAR_MS    5000u
#define UDS_S3_MS        5000u
#define UDS_PENDING_REPEAT_MS 2000u

typedef enum { UDS_LINK_CAN = 0, UDS_LINK_UART = 1 } uds_link_t;

/* Handler results: a positive length is a positive response of that many
 * bytes in rsp; UDS_PENDING asks for 0x78 and a later call; a negative
 * value is -(NRC). */
#define UDS_PENDING (-1000)
#define UDS_NRC(n)  (-(int)(n))

typedef struct uds_ctx uds_ctx_t;

typedef int (*uds_handler_t)(uds_ctx_t *c, const uint8_t *req, size_t len, uint8_t *rsp,
                             bool resume);

typedef struct {
    uint8_t sid;
    uint8_t min_len;         /* including the SID */
    uint8_t sessions;        /* UDS_SESS_MASK_* where the service is allowed */
    uint8_t needs_security;  /* 1: SecurityAccess level 1 must be unlocked */
    uint8_t functional_ok;   /* 1: acted on when functionally addressed */
    uds_handler_t handler;
} uds_service_t;

typedef struct {
    uint32_t (*now_ms)(void *ctx);
    int (*send)(void *ctx, uds_link_t link, const uint8_t *data, size_t len);
    void (*on_session_change)(void *ctx, uint8_t session); /* S3 expiry, 10 xx */
    void *ctx;
} uds_platform_t;

struct uds_ctx {
    const uds_service_t *table;
    size_t n;
    const uds_platform_t *p;
    uint8_t session;
    bool security_unlocked;
    uint32_t last_request_ms;
    /* pending request */
    bool pending;
    uint8_t pend_req[UDS_MAX_PDU];
    size_t pend_len;
    const uds_service_t *pend_svc;
    uds_link_t pend_link;
    uint32_t last_78_ms;
    uds_link_t link;          /* link of the request being handled */
    uint8_t rsp[UDS_MAX_PDU];
    void *app;                /* service-specific state (boot services) */
    uint32_t stats_requests, stats_nrc;
};

void uds_init(uds_ctx_t *c, const uds_service_t *table, size_t n, const uds_platform_t *p,
              void *app);
void uds_on_request(uds_ctx_t *c, const uint8_t *req, size_t len, uds_link_t link,
                    bool functional);
void uds_tick(uds_ctx_t *c);
/* Send a response pending (7F SID 78) now; for handlers between long steps. */
void uds_send_pending(uds_ctx_t *c, uint8_t sid);
uint32_t uds_now(const uds_ctx_t *c);

#endif /* TSN_UDS_SERVER_H */
