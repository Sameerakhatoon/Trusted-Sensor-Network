/* SPDX-License-Identifier: Apache-2.0 */
/*
 * test_agent: the command server that drives Renode and HIL tests over the
 * framed protocol (BM-DIAG-02). It answers PING within 10 ms while idle: the
 * main loop only polls the protocol and the periodic services.
 *
 * Test-only commands (GPIO, buses, fault injection, on-target tests) are
 * compiled out of release images (ADR-012).
 */
#include <string.h>

#include "bm_app.h"
#include "bm_cpu.h"
#include "bm_log.h"
#include "bm_time.h"
#include "test_cmds.h"
#if !BM_RELEASE
#include "bench_cmds.h"
#include "periph_cmds.h"
#endif

int main(void)
{
#if !BM_RELEASE
    bm_bench_boot_trace(); /* TP0 high first thing when armed (HIL-BOOT-01) */
#endif
    static bm_proto_cmd_t cmds[24];
    uint32_t n = 0U;
    for (uint32_t i = 0U; (i < g_bm_test_cmd_count) && (n < 24U); i++) {
        cmds[n++] = g_bm_test_cmds[i];
    }
#if !BM_RELEASE
    for (uint32_t i = 0U; (i < g_bm_periph_cmd_count) && (n < 24U); i++) {
        cmds[n++] = g_bm_periph_cmds[i];
    }
#endif
    const bm_app_cfg_t cfg = {
        .extra_cmds = cmds,
        .n_extra = n,
        .baud = 0U,
    };
    const bm_err_t err = bm_app_init(&cfg);
    if (err != BM_OK) {
        bm_app_print("init error %d\r\n", (int)err);
    }
    bm_test_agent_init();
    bm_app_print("test_agent ready\r\n");

    for (;;) {
        bm_app_poll();
        bm_test_agent_poll();
        bm_wfi(); /* the 1 ms tick or any interrupt wakes the loop */
    }
}
