/*
 * evlog.c - event log ring, COBS framing and CRC-16 (spec 6.23).
 * COBS: Cheshire and Baker, "Consistent Overhead Byte Stuffing", 1999.
 * CRC-16/CCITT-FALSE: polynomial 0x1021, init 0xFFFF, no reflection.
 */
#include "evlog.h"

#include <string.h>

static evlog_crc32_fn crc32_fn;
static evlog_time_fn time_fn;

static uint32_t hdr_crc(const evlog_ring_t *r)
{
    uint32_t h[2] = {r->magic, r->rd};
    return crc32_fn != NULL ? crc32_fn(h, sizeof h) : (h[0] ^ h[1] ^ 0xA5A5A5A5u);
}

bool evlog_attach(evlog_ring_t *r, evlog_crc32_fn crc, evlog_time_fn now)
{
    crc32_fn = crc;
    time_fn = now;
    bool ok = r->magic == EVLOG_MAGIC && r->hdr_crc == hdr_crc(r) &&
              (int32_t)(r->wr - r->rd) >= 0;
    if (ok) {
        /* Records reserved but never completed before the reset stay
         * unreadable; skip past them instead of waiting forever. */
        uint32_t end = r->wr;
        while (r->rd != end && r->seq[r->rd % EVLOG_RECORDS] != r->rd + 1u &&
               (int32_t)(end - r->rd) > 0) {
            r->rd++;
        }
        return true;
    }
    memset(r, 0, sizeof *r);
    r->magic = EVLOG_MAGIC;
    r->hdr_crc = hdr_crc(r);
    return false;
}

void evlog_put(evlog_ring_t *r, uint16_t id, uint8_t level, uint8_t task, uint32_t a0, uint32_t a1)
{
    uint32_t s = __atomic_fetch_add(&r->wr, 1u, __ATOMIC_RELAXED); /* LDREX/STREX loop */
    uint32_t i = s % EVLOG_RECORDS;
    r->seq[i] = 0u; /* the slot is being rewritten */
    __atomic_thread_fence(__ATOMIC_RELEASE);
    evlog_rec_t *e = &r->rec[i];
    e->ts_ms = time_fn != NULL ? time_fn() : 0u;
    e->id = id;
    e->level = level;
    e->task = task;
    e->arg0 = a0;
    e->arg1 = a1;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    r->seq[i] = s + 1u; /* complete */
}

bool evlog_get(evlog_ring_t *r, evlog_rec_t *out, uint32_t *dropped)
{
    uint32_t wr = __atomic_load_n(&r->wr, __ATOMIC_ACQUIRE);
    if ((int32_t)(wr - r->rd) > (int32_t)EVLOG_RECORDS) {
        uint32_t lost = wr - r->rd - EVLOG_RECORDS; /* FW-LOG-07 */
        r->dropped += lost;
        r->rd += lost;
        if (dropped != NULL) {
            *dropped += lost;
        }
    }
    if (r->rd == wr) {
        return false;
    }
    uint32_t i = r->rd % EVLOG_RECORDS;
    if (__atomic_load_n(&r->seq[i], __ATOMIC_ACQUIRE) != r->rd + 1u) {
        return false; /* reserved, not finished yet */
    }
    *out = r->rec[i];
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (r->seq[i] != r->rd + 1u) {
        return false; /* overwritten while copying: try again later */
    }
    r->rd++;
    return true;
}

void evlog_seal(evlog_ring_t *r) { r->hdr_crc = hdr_crc(r); }

void evlog_pack(const evlog_rec_t *r, uint8_t o[16])
{
    o[0] = (uint8_t)r->ts_ms;
    o[1] = (uint8_t)(r->ts_ms >> 8);
    o[2] = (uint8_t)(r->ts_ms >> 16);
    o[3] = (uint8_t)(r->ts_ms >> 24);
    o[4] = (uint8_t)r->id;
    o[5] = (uint8_t)(r->id >> 8);
    o[6] = r->level;
    o[7] = r->task;
    for (int k = 0; k < 4; k++) {
        o[8 + k] = (uint8_t)(r->arg0 >> (8 * k));
        o[12 + k] = (uint8_t)(r->arg1 >> (8 * k));
    }
}

uint16_t evlog_tail(const evlog_ring_t *r, uint8_t *out, uint16_t cap)
{
    if (cap < 4u) {
        return 0;
    }
    uint32_t max = (uint32_t)(cap - 4u) / 16u;
    uint32_t wr = r->wr;
    uint32_t avail = wr < EVLOG_RECORDS ? wr : EVLOG_RECORDS;
    uint32_t n = avail < max ? avail : max;
    if (n > 127u) {
        n = 127u;
    }
    out[0] = 1u;
    uint16_t pos = 4u;
    uint32_t got = 0;
    for (uint32_t s = wr - n; s != wr; s++) {
        uint32_t i = s % EVLOG_RECORDS;
        if (r->seq[i] == s + 1u) {
            evlog_pack(&r->rec[i], &out[pos]);
            pos = (uint16_t)(pos + 16u);
            got++;
        }
    }
    out[1] = (uint8_t)got;
    out[2] = (uint8_t)r->dropped;
    out[3] = (uint8_t)(r->dropped >> 8);
    return pos;
}

uint16_t evlog_crc16(const uint8_t *p, size_t n)
{
    uint16_t crc = 0xFFFFu;
    while (n-- > 0u) {
        crc = (uint16_t)(crc ^ (uint16_t)(*p++ << 8));
        for (int i = 0; i < 8; i++) {
            uint32_t c = (uint32_t)crc << 1;
            if ((crc & 0x8000u) != 0u) {
                c ^= 0x1021u;
            }
            crc = (uint16_t)(c & 0xFFFFu);
        }
    }
    return crc;
}

size_t evlog_frame(const uint8_t *p, size_t n, uint8_t *out)
{
    uint8_t buf[256];
    if (n + 2u > sizeof buf) {
        return 0;
    }
    memcpy(buf, p, n);
    uint16_t c = evlog_crc16(p, n);
    buf[n] = (uint8_t)(c >> 8);
    buf[n + 1u] = (uint8_t)c;
    n += 2u;
    size_t o = 0, code_at = o++;
    uint8_t code = 1;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == 0u) {
            out[code_at] = code;
            code_at = o++;
            code = 1;
        } else {
            out[o++] = buf[i];
            if (++code == 0xFFu) {
                out[code_at] = code;
                code_at = o++;
                code = 1;
            }
        }
    }
    out[code_at] = code;
    out[o++] = 0u; /* frame delimiter */
    return o;
}
