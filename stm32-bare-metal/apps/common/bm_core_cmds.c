/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Release-safe protocol commands (ADR-012): PING, GET_INFO, RESET,
 * GET_CRASH, CLEAR_CRASH and STATS. Body layouts are documented in
 * docs/design/protocol.md and implemented on the host in tools/bmtool.
 */
#include <string.h>

#include "bm_app.h"
#include "bm_bkp_map.h"
#include "bm_clock.h"
#include "bm_diag.h"
#include "bm_dma.h"
#include "bm_log.h"
#include "bm_regs.h"
#include "bm_sys.h"
#include "bm_time.h"
#include "bm_uart.h"

#ifndef BM_VERSION_STRING
#define BM_VERSION_STRING "unknown"
#endif

extern uint8_t g_bm_app_acc_type;
extern uint8_t g_bm_app_rtc_src;

static bm_err_t cmd_ping(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *body, size_t len, uint8_t *resp,
                         size_t *rlen)
{
    (void)p;
    (void)h;
    const size_t n = (len > (BM_PROTO_MAX_BODY - 1U)) ? (BM_PROTO_MAX_BODY - 1U) : len;
    (void)memcpy(resp, body, n);
    *rlen = n;
    return BM_OK;
}

/* GET_INFO reply (BM-DIAG-03), little-endian:
 *  0  info version (1)           1  version string length n
 *  2  version string (n bytes)   then: build ID (20), IDCODE (4), reset cause
 *  (1), raw RCC_CSR (4), software reason (1), uptime ms (4), clock status (1),
 *  accelerometer type (1), RTC source (1), crash count (4), boot count (4),
 *  BOR level (1), safe mode (1), CSS events (4), DBGMCU_CR (4).
 * Fields are only ever appended, so a reader that knows fewer of them still
 * parses the start. DBGMCU_CR is here because release images, which have no
 * test commands, must show DBG_SLEEP, DBG_STOP and DBG_STANDBY clear
 * (BM-PWR-06, HIL-PWR-01). */
static bm_err_t cmd_get_info(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *body, size_t len, uint8_t *resp,
                             size_t *rlen)
{
    (void)p;
    (void)h;
    (void)body;
    (void)len;
    const bm_diag_boot_t *b = bm_diag_boot();
    size_t o = 0U;
    const size_t vlen = strlen(BM_VERSION_STRING) > 40U ? 40U : strlen(BM_VERSION_STRING);
    resp[o++] = BM_INFO_VERSION;
    resp[o++] = (uint8_t)vlen;
    (void)memcpy(&resp[o], BM_VERSION_STRING, vlen);
    o += vlen;
    (void)memcpy(&resp[o], bm_diag_build_id(), 20U);
    o += 20U;
    bm_put_le32(&resp[o], bm_sys_idcode());
    o += 4U;
    resp[o++] = (uint8_t)b->cause;
    bm_put_le32(&resp[o], b->raw_csr);
    o += 4U;
    resp[o++] = (uint8_t)b->sw_reason;
    bm_put_le32(&resp[o], bm_time_ms());
    o += 4U;
    resp[o++] = (uint8_t)bm_clock_status();
    resp[o++] = g_bm_app_acc_type;
    resp[o++] = g_bm_app_rtc_src;
    bm_put_le32(&resp[o], b->crash_count);
    o += 4U;
    bm_put_le32(&resp[o], b->boot_count);
    o += 4U;
    resp[o++] = (uint8_t)((BM_RD(BM_FLASHIF->OPTCR) >> BM_FLASH_OPTCR_BOR_LEV_Pos) & 3U);
    resp[o++] = b->safe_mode ? 1U : 0U;
    bm_put_le32(&resp[o], bm_clock_css_events());
    o += 4U;
    bm_put_le32(&resp[o], BM_RD(BM_DBGMCU->CR));
    o += 4U;
    *rlen = o;
    return BM_OK;
}

static bm_err_t cmd_reset(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *body, size_t len, uint8_t *resp,
                          size_t *rlen)
{
    (void)p;
    (void)h;
    (void)body;
    (void)len;
    (void)resp;
    *rlen = 0U;
    /* Reply first, let it drain, then reset with the host reason. */
    bm_ignore(bm_proto_send(&g_bm_proto, BM_PT_RESET, h->seq, BM_PROTO_FLAG_RESPONSE, "\0", 1U));
    bm_ignore(bm_uart_flush(50U));
    bm_sys_reset(BM_SWRESET_HOST);
}

/* GET_CRASH request: slot (0xFF = backup SRAM record, n = n-th newest in the
 * flash ring), part (0 or 1). Reply: total length (2), offset (2), data. The
 * 416-byte record needs two parts of at most 240 bytes. */
#define CRASH_PART 240U
static bm_err_t cmd_get_crash(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *body, size_t len, uint8_t *resp,
                              size_t *rlen)
{
    (void)p;
    (void)h;
    (void)len;
    static bm_crash_record_v1 rec;
    if (body[0] == 0xFFU) {
        (void)memcpy(&rec, bm_diag_bkp_record(), sizeof rec);
        if (!bm_crash_valid(&rec)) {
            *rlen = 0U;
            return BM_ERR_STATE;
        }
    } else {
        const bm_err_t err = bm_diag_ring_read(body[0], &rec);
        if (err != BM_OK) {
            *rlen = 0U;
            return err;
        }
    }
    const uint32_t off = (len > 1U) ? ((uint32_t)body[1] * CRASH_PART) : 0U;
    if (off >= sizeof rec) {
        *rlen = 0U;
        return BM_ERR_RANGE;
    }
    const uint32_t n = ((sizeof rec - off) > CRASH_PART) ? CRASH_PART : (uint32_t)(sizeof rec - off);
    bm_put_le16(&resp[0], (uint16_t)sizeof rec);
    bm_put_le16(&resp[2], (uint16_t)off);
    (void)memcpy(&resp[4], &((const uint8_t *)&rec)[off], n);
    *rlen = 4U + n;
    return BM_OK;
}

static bm_err_t cmd_clear_crash(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *body, size_t len, uint8_t *resp,
                                size_t *rlen)
{
    (void)p;
    (void)h;
    (void)resp;
    *rlen = 0U;
    if ((len > 0U) && (body[0] == 0xFFU)) {
        (void)memset(bm_diag_bkp_record(), 0, sizeof(bm_crash_record_v1));
        return BM_OK;
    }
    return bm_diag_ring_clear();
}

/* STATS: a list of blocks, each [id (1), length (1), little-endian u32s]. */
static size_t put_block(uint8_t *resp, size_t o, uint8_t id, const uint32_t *v, size_t n)
{
    if ((o + 2U + (n * 4U)) > (BM_PROTO_MAX_BODY - 1U)) {
        return o;
    }
    resp[o++] = id;
    resp[o++] = (uint8_t)(n * 4U);
    for (size_t i = 0U; i < n; i++) {
        bm_put_le32(&resp[o], v[i]);
        o += 4U;
    }
    return o;
}

/* Hook for images to append their own driver counters (I2C, CAN, ...). */
__attribute__((weak)) size_t bm_app_stats_extra(uint8_t *resp, size_t o, size_t cap)
{
    (void)resp;
    (void)cap;
    return o;
}

static bm_err_t cmd_stats(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *body, size_t len, uint8_t *resp,
                          size_t *rlen)
{
    (void)h;
    (void)body;
    (void)len;
    size_t o = 0U;
    bm_uart_stats_t u;
    bm_uart_get_stats(&u);
    const uint32_t uv[] = {u.rx_bytes,   u.tx_bytes,   u.overrun,     u.framing,    u.noise,      u.parity,
                           u.rx_dropped, u.tx_dropped, u.idle_events, u.dma_errors, u.rx_circular};
    o = put_block(resp, o, 1U, uv, sizeof uv / sizeof uv[0]);
    const bm_proto_stats_t *ps = &p->stats;
    const uint32_t pv[] = {ps->frames_ok, ps->crc_errors,   ps->cobs_errors, ps->oversize,   ps->bad_version,
                           ps->too_short, ps->unknown_type, ps->rx_overflow, ps->tx_dropped, ps->responses};
    o = put_block(resp, o, 2U, pv, sizeof pv / sizeof pv[0]);
    bm_log_stats_t l;
    bm_log_get_stats(&l);
    const uint32_t lv[] = {l.emitted, l.dropped, l.filtered, l.ring_records};
    o = put_block(resp, o, 3U, lv, sizeof lv / sizeof lv[0]);
    const bm_diag_boot_t *b = bm_diag_boot();
    const uint32_t dv[] = {(uint32_t)b->cause, b->raw_csr,     b->boot_count,        b->crash_count,
                           b->iwdg_resets,     b->wwdg_resets, bm_clock_css_events()};
    o = put_block(resp, o, 4U, dv, sizeof dv / sizeof dv[0]);
    o = bm_app_stats_extra(resp, o, BM_PROTO_MAX_BODY - 1U);
    *rlen = o;
    return BM_OK;
}

const bm_proto_cmd_t g_bm_core_cmds[] = {
    {BM_PT_PING, 0U, true, cmd_ping},
    {BM_PT_GET_INFO, 0U, true, cmd_get_info},
    {BM_PT_RESET, 0U, true, cmd_reset},
    {BM_PT_GET_CRASH, 1U, true, cmd_get_crash},
    {BM_PT_CLEAR_CRASH, 0U, true, cmd_clear_crash},
    {BM_PT_STATS, 0U, true, cmd_stats},
};
const uint32_t g_bm_core_cmd_count = sizeof g_bm_core_cmds / sizeof g_bm_core_cmds[0];
