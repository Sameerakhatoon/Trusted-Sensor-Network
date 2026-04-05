/* upd_uds.h - UDS operations backed by the update agent. */
#ifndef UPD_UDS_H
#define UPD_UDS_H

#include "quiet.h"
#include "uds.h"
#include "upd.h"

typedef struct {
    upd_ctx_t *upd;
    /* RID 0xF0F0 (debug builds): op, task trace ID, argument; NULL disables. */
    int (*inject)(uint8_t op, uint8_t task, uint32_t arg);
    void (*reset)(uint8_t kind);
    bool check_pending; /* RID 0xFF01 answered 0x78, the check runs on continue */
    quiet_t *quiet;     /* RID 0xFF02 quiet mode (FW-PWR-05); NULL disables it */
    uds_ops_t ops;
} upd_uds_t;

void upd_uds_bind(upd_uds_t *b);

#endif
