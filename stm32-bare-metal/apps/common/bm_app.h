/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Shared bring-up for the firmware images: board pins, NVIC, traps, time
 * base, diagnostics, UART with the framed protocol and tokenized logging,
 * and the boot banner. Every app calls bm_app_init() first in main().
 */
#ifndef BM_APP_H
#define BM_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"
#include "bm_proto.h"

extern bm_proto_t g_bm_proto;

typedef struct {
    const bm_proto_cmd_t *extra_cmds; /* app commands, appended to the core set */
    uint32_t n_extra;
    uint32_t baud;
} bm_app_cfg_t;

bm_err_t bm_app_init(const bm_app_cfg_t *cfg);
/* Main loop step: protocol parsing and periodic work. */
void bm_app_poll(void);
/* Text line on the console followed by a 0x00 delimiter, so a frame decoder
 * on the host resynchronises after it. */
void bm_app_print(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Core commands available in every image (release-safe ones included). */
extern const bm_proto_cmd_t g_bm_core_cmds[];
extern const uint32_t g_bm_core_cmd_count;

/* GET_INFO layout version, bumped when an existing field moves or changes
 * meaning. A field appended at the end keeps the version: readers take it
 * when the reply is long enough (dbgmcu_cr was added that way). */
#define BM_INFO_VERSION 1U

#endif /* BM_APP_H */
