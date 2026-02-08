/*
 * uds.h - the application side of ISO 14229-1 UDS (spec 6.19).
 *
 * Pure C, table driven: {sid, minimum length, sessions, handler}. Handlers
 * return a response length or a negative NRC. A handler that needs longer
 * than P2server returns UDS_PENDING; the server then sends NRC 0x78 and
 * calls uds_continue() until the final answer is ready (FW-UDS-06). Time is
 * passed in, so the host tests drive sessions and S3 (T-HOST-12).
 */
#ifndef UDS_H
#define UDS_H

#include <stdbool.h>
#include <stdint.h>

#include "can_ids.h"

#define UDS_PENDING (-0x1000)
#define UDS_NO_RESPONSE (-0x2000)
#define UDS_SESSION_BIT(s) (1u << (s))
#define UDS_ANY_SESSION 0x0Eu

/* Read one DID into out; return its length or a negative NRC. */
typedef int (*uds_did_read_fn)(void *ctx, uint16_t did, uint8_t *out, uint16_t cap);

/* Download services forwarded to the update agent (6.20). */
typedef struct {
    int (*session_change)(void *ctx, uint8_t from, uint8_t to);   /* NRC to refuse */
    int (*routine)(void *ctx, uint8_t sub, uint16_t rid, const uint8_t *opt, uint16_t n,
                   uint8_t *status, uint16_t cap);                /* len, NRC or PENDING */
    int (*routine_continue)(void *ctx, uint8_t *status, uint16_t cap);
    int (*request_download)(void *ctx, uint8_t alfid, uint32_t addr, uint32_t size,
                            uint16_t *max_block);
    int (*transfer)(void *ctx, uint8_t bsc, const uint8_t *data, uint16_t n);
    int (*transfer_exit)(void *ctx);
    void (*reset)(void *ctx, uint8_t kind);                       /* after the response */
    void *ctx;
} uds_ops_t;

typedef struct {
    uint8_t session;
    uint32_t s3_deadline;
    bool s3_running;
    uds_did_read_fn read_did;
    void *did_ctx;
    const uds_ops_t *ops;
    bool security_unlocked;
    uint32_t seed;
    uint8_t pending_sid;      /* service waiting in uds_continue, 0 if none */
    uint16_t pending_rid;     /* routine that answered UDS_PENDING */
    uint8_t reset_kind;       /* 0 or the 0x11 sub-function to perform */
    uint32_t requests, nrcs;
} uds_server_t;

void uds_init(uds_server_t *s, uds_did_read_fn rd, void *did_ctx, const uds_ops_t *ops);
/* Handle one request. Returns the response length (0: send nothing). */
int uds_handle(uds_server_t *s, const uint8_t *req, uint16_t len, bool functional, uint8_t *rsp,
               uint16_t cap, uint32_t now);
/* For a service that answered UDS_PENDING: the final response or another
 * 7F xx 78. Returns the length; *done says whether this is final. */
int uds_continue(uds_server_t *s, uint8_t *rsp, uint16_t cap, bool *done, uint32_t now);
/* S3 expiry back to the default session (FW-UDS-02). */
void uds_tick(uds_server_t *s, uint32_t now);
/* The reset to perform once the response is on the bus, or 0. */
uint8_t uds_take_reset(uds_server_t *s);

#endif
