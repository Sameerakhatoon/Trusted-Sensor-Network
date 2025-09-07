/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_ring.h"

#include <string.h>

#include "bm_cpu.h"

bool bm_ring_init(bm_ring_t *r, uint8_t *buf, uint32_t size)
{
    if ((r == NULL) || (buf == NULL) || (size < 2U) || ((size & (size - 1U)) != 0U)) {
        return false;
    }
    r->buf = buf;
    r->mask = size - 1U;
    r->head = 0U;
    r->tail = 0U;
    return true;
}

uint32_t bm_ring_count(const bm_ring_t *r)
{
    return r->head - r->tail;
}

uint32_t bm_ring_space(const bm_ring_t *r)
{
    return (r->mask + 1U) - (r->head - r->tail);
}

uint32_t bm_ring_put(bm_ring_t *r, const void *data, uint32_t len)
{
    const uint8_t *src = (const uint8_t *)data;
    const uint32_t head = r->head;
    const uint32_t space = (r->mask + 1U) - (head - r->tail);
    const uint32_t n = (len < space) ? len : space;
    const uint32_t idx = head & r->mask;
    const uint32_t first = ((r->mask + 1U) - idx < n) ? ((r->mask + 1U) - idx) : n;

    (void)memcpy(&r->buf[idx], src, first);
    (void)memcpy(&r->buf[0], &src[first], n - first);
    bm_dmb(); /* data visible before the new head */
    r->head = head + n;
    return n;
}

uint32_t bm_ring_get(bm_ring_t *r, void *data, uint32_t len)
{
    uint8_t *dst = (uint8_t *)data;
    const uint32_t tail = r->tail;
    const uint32_t count = r->head - tail;
    const uint32_t n = (len < count) ? len : count;
    const uint32_t idx = tail & r->mask;
    const uint32_t first = ((r->mask + 1U) - idx < n) ? ((r->mask + 1U) - idx) : n;

    bm_dmb(); /* read data after seeing head */
    (void)memcpy(dst, &r->buf[idx], first);
    (void)memcpy(&dst[first], &r->buf[0], n - first);
    bm_dmb();
    r->tail = tail + n;
    return n;
}

uint32_t bm_ring_peek_contig(const bm_ring_t *r, const uint8_t **ptr)
{
    const uint32_t tail = r->tail;
    const uint32_t count = r->head - tail;
    const uint32_t idx = tail & r->mask;
    const uint32_t to_end = (r->mask + 1U) - idx;
    bm_dmb();
    *ptr = &r->buf[idx];
    return (count < to_end) ? count : to_end;
}

void bm_ring_consume(bm_ring_t *r, uint32_t len)
{
    const uint32_t count = r->head - r->tail;
    bm_dmb();
    r->tail = r->tail + ((len < count) ? len : count);
}

void bm_ring_flush(bm_ring_t *r)
{
    r->tail = r->head;
}
