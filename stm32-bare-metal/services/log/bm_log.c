/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_log.h"

#include <string.h>

#include "bm_bkp_map.h"
#include "bm_cobs.h"
#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_crc32.h"
#include "bm_nvic.h"
#include "bm_regs.h"

/* Offset 0 of .logfmt holds this byte, so no real token is 0. */
static const char s_logfmt_first[] __attribute__((section(".logfmt.first"), used)) = "";

static bm_log_frame_sink_t s_sink;
static uint8_t *s_area;
static uint32_t s_slots;
static uint16_t s_seq;
static uint32_t s_next_slot;
static uint8_t s_level[BM_LOG_MODULES] = {BM_LOG_LEVEL, BM_LOG_LEVEL, BM_LOG_LEVEL, BM_LOG_LEVEL,
                                          BM_LOG_LEVEL, BM_LOG_LEVEL, BM_LOG_LEVEL, BM_LOG_LEVEL};
static bool s_itm;
static bm_log_stats_t s_stats;

#define AREA_HDR_SIZE 16U

size_t bm_log_put_varint(uint8_t *out, uint32_t v)
{
    size_t n = 0U;
    while (v >= 0x80U) {
        out[n++] = (uint8_t)(v | 0x80U);
        v >>= 7;
    }
    out[n++] = (uint8_t)v;
    return n;
}

size_t bm_log_get_varint(const uint8_t *in, size_t len, uint32_t *v)
{
    uint32_t r = 0U;
    for (size_t i = 0U; (i < len) && (i < 5U); i++) {
        r |= (uint32_t)(in[i] & 0x7FU) << (7U * i);
        if ((in[i] & 0x80U) == 0U) {
            *v = r;
            return i + 1U;
        }
    }
    return 0U;
}

size_t bm_log_encode(uint8_t level, uint8_t module, uint32_t token, const bm_log_arg_t *args, uint32_t nargs,
                     uint8_t *out, size_t cap)
{
    uint8_t tmp[5];
    size_t o = 0U;
    if ((cap < 8U) || (nargs > BM_LOG_MAX_ARGS)) {
        return 0U;
    }
    out[o++] = (uint8_t)((level & 0x0FU) | (uint8_t)(module << 4));
    o += bm_log_put_varint(&out[o], token);
    out[o++] = (uint8_t)nargs;
    for (uint32_t a = 0U; a < nargs; a++) {
        if (args[a].type == BM_LOG_ARG_STR) {
            const char *s = (args[a].s != NULL) ? args[a].s : "";
            size_t n = strlen(s);
            if (n > BM_LOG_MAX_STR) {
                n = BM_LOG_MAX_STR;
            }
            if ((o + 2U + n) > cap) {
                return 0U;
            }
            out[o++] = (uint8_t)BM_LOG_ARG_STR;
            out[o++] = (uint8_t)n;
            (void)memcpy(&out[o], s, n);
            o += n;
        } else {
            const size_t vn = bm_log_put_varint(tmp, bm_log_zigzag(args[a].i));
            if ((o + 1U + vn) > cap) {
                return 0U;
            }
            out[o++] = (uint8_t)BM_LOG_ARG_INT;
            (void)memcpy(&out[o], tmp, vn);
            o += vn;
        }
    }
    return o;
}

void bm_log_init(bm_log_frame_sink_t frame_sink, void *bkpsram_log_area, size_t area_len)
{
    s_sink = frame_sink;
    s_area = (uint8_t *)bkpsram_log_area;
    s_slots = 0U;
    if ((s_area != NULL) && (area_len > AREA_HDR_SIZE)) {
        s_slots = (uint32_t)((area_len - AREA_HDR_SIZE) / BM_LOG_SLOT_SIZE);
        bm_bkp_area_hdr_t hdr;
        (void)memcpy(&hdr, s_area, sizeof hdr);
        if ((hdr.magic != BM_LOG_RING_MAGIC) || (hdr.version != 1U)) {
            /* First power-up or a corrupted backup domain: clear the area. */
            (void)memset(s_area, 0, area_len);
            hdr.magic = BM_LOG_RING_MAGIC;
            hdr.version = 1U;
            hdr.length = 0U; /* each slot carries its own CRC-8 */
            hdr.crc32 = 0U;
            (void)memcpy(s_area, &hdr, sizeof hdr);
        }
        /* Continue after the newest record so replay order holds. */
        uint16_t best = 0U;
        bool any = false;
        for (uint32_t i = 0U; i < s_slots; i++) {
            const bm_log_slot_t *sl =
                (const bm_log_slot_t *)(const void *)&s_area[AREA_HDR_SIZE + (i * BM_LOG_SLOT_SIZE)];
            if ((sl->len != 0U) && (!any || ((int16_t)(sl->seq - best) > 0))) {
                best = sl->seq;
                s_next_slot = (i + 1U) % s_slots;
                any = true;
            }
        }
        s_seq = any ? (uint16_t)(best + 1U) : 1U;
    }
}

void bm_log_set_level(uint8_t module, uint8_t level)
{
    if (module < BM_LOG_MODULES) {
        s_level[module] = level;
    }
}

uint8_t bm_log_get_level(uint8_t module)
{
    return (module < BM_LOG_MODULES) ? s_level[module] : 0U;
}

void bm_log_enable_itm(bool enable)
{
    s_itm = enable;
}

static void ring_append(const uint8_t *rec, size_t len)
{
    if ((s_area == NULL) || (s_slots == 0U) || (len > (BM_LOG_SLOT_SIZE - 4U))) {
        return;
    }
    bm_log_slot_t *sl = (bm_log_slot_t *)(void *)&s_area[AREA_HDR_SIZE + (s_next_slot * BM_LOG_SLOT_SIZE)];
    sl->len = 0U; /* mark torn while writing */
    (void)memcpy(sl->data, rec, len);
    sl->seq = s_seq;
    sl->crc8 = bm_crc8(0U, rec, len);
    sl->len = (uint8_t)len;
    s_seq++;
    s_next_slot = (s_next_slot + 1U) % s_slots;
    s_stats.ring_records++;
}

/* ITM stimulus port 1: the record COBS-encoded and a 0x00 delimiter, so a
 * reader of the SWO stream splits records the same way as UART frames. */
static void itm_write(const uint8_t *rec, size_t len)
{
    bm_itm_regs_t *itm = BM_ITM;
    if (((BM_RD(itm->TCR) & BM_ITM_TCR_ITMENA) == 0U) || ((BM_RD(itm->TER) & BM_BIT(1)) == 0U)) {
        return;
    }
    uint8_t enc[BM_COBS_MAX_ENCODED(BM_LOG_MAX_RECORD) + 1U];
    size_t n = bm_cobs_encode(rec, len, enc, sizeof enc - 1U);
    if (n == 0U) {
        return;
    }
    enc[n++] = 0U;
    for (size_t i = 0U; i < n; i++) {
        uint32_t spins = 1000U;
        while ((BM_RD(itm->PORT[1]) == 0U) && (spins > 0U)) {
            spins--;
        }
        BM_WR(itm->PORT[1], enc[i]);
    }
}

void bm_log_emit(uint8_t level, uint8_t module, uint32_t token, const bm_log_arg_t *args, uint32_t nargs)
{
    if ((module >= BM_LOG_MODULES) || (level > s_level[module])) {
        s_stats.filtered++;
        return;
    }
    uint8_t rec[BM_LOG_MAX_RECORD];
    const size_t len = bm_log_encode(level, module, token, args, nargs, rec, sizeof rec);
    if (len == 0U) {
        s_stats.dropped++;
        return;
    }
    const uint32_t prev = bm_crit_enter();
    ring_append(rec, len);
    s_stats.emitted++;
    bm_crit_exit(prev);
    if (s_itm) {
        itm_write(rec, len);
    }
    if ((s_sink != NULL) && (s_sink(rec, len) != BM_OK)) {
        s_stats.dropped++;
    }
}

void bm_log_get_stats(bm_log_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}

uint32_t bm_log_replay(const void *area, size_t area_len, bm_log_replay_cb_t cb, void *ctx)
{
    const uint8_t *a = (const uint8_t *)area;
    if ((a == NULL) || (area_len <= AREA_HDR_SIZE)) {
        return 0U;
    }
    bm_bkp_area_hdr_t hdr;
    (void)memcpy(&hdr, a, sizeof hdr);
    if (hdr.magic != BM_LOG_RING_MAGIC) {
        return 0U;
    }
    const uint32_t slots = (uint32_t)((area_len - AREA_HDR_SIZE) / BM_LOG_SLOT_SIZE);
    /* Oldest first: find the smallest sequence number (wrap-aware relative to
     * the newest), then walk forward. */
    uint32_t count = 0U;
    uint16_t newest = 0U;
    bool any = false;
    for (uint32_t i = 0U; i < slots; i++) {
        bm_log_slot_t sl;
        (void)memcpy(&sl, &a[AREA_HDR_SIZE + (i * BM_LOG_SLOT_SIZE)], sizeof sl);
        if ((sl.len != 0U) && (!any || ((int16_t)(sl.seq - newest) > 0))) {
            newest = sl.seq;
            any = true;
        }
    }
    if (!any) {
        return 0U;
    }
    const uint16_t oldest = (uint16_t)(newest - (uint16_t)(slots - 1U));
    for (uint16_t k = 0U; k < slots; k++) {
        const uint16_t want = (uint16_t)(oldest + k);
        for (uint32_t i = 0U; i < slots; i++) {
            bm_log_slot_t sl;
            (void)memcpy(&sl, &a[AREA_HDR_SIZE + (i * BM_LOG_SLOT_SIZE)], sizeof sl);
            if ((sl.len != 0U) && (sl.seq == want) && (sl.len <= sizeof sl.data) &&
                (bm_crc8(0U, sl.data, sl.len) == sl.crc8)) {
                if (cb != NULL) {
                    cb(sl.data, sl.len, ctx);
                }
                count++;
                break;
            }
        }
    }
    return count;
}

void bm_log_flush(void)
{
    bm_dsb();
}

#if !defined(BM_RELEASE) || !BM_RELEASE
void bm_log_test_tear(void)
{
    if ((s_area == NULL) || (s_slots == 0U)) {
        return;
    }
    const uint32_t prev = bm_crit_enter();
    bm_log_slot_t *sl = (bm_log_slot_t *)(void *)&s_area[AREA_HDR_SIZE + (s_next_slot * BM_LOG_SLOT_SIZE)];
    const uint8_t len = (uint8_t)sizeof sl->data;
    sl->seq = s_seq;
    sl->len = len;
    sl->crc8 = (uint8_t)~bm_crc8(0U, sl->data, len); /* the body was never written */
    s_seq++;
    s_next_slot = (s_next_slot + 1U) % s_slots;
    bm_crit_exit(prev);
}
#endif
