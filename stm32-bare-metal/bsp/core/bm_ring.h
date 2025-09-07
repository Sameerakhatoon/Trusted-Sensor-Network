/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Single-producer, single-consumer byte ring (C4, UT-RING-01, ADR-014).
 *
 * Lock-free for one producer and one consumer in different contexts (an ISR
 * and the main loop): the producer writes only head, the consumer only tail,
 * and each publishes its index after the data with a memory barrier. The size
 * is a power of two and the indices run freely, so full and empty are told
 * apart without a wasted slot: count = head - tail.
 */
#ifndef BM_RING_H
#define BM_RING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *buf;
    uint32_t mask;          /* size - 1 */
    volatile uint32_t head; /* written by the producer */
    volatile uint32_t tail; /* written by the consumer */
} bm_ring_t;

/* size must be a power of two, at least 2. Returns false otherwise. */
bool bm_ring_init(bm_ring_t *r, uint8_t *buf, uint32_t size);
uint32_t bm_ring_count(const bm_ring_t *r);
uint32_t bm_ring_space(const bm_ring_t *r);
static inline uint32_t bm_ring_size(const bm_ring_t *r)
{
    return r->mask + 1U;
}

/* Producer side: copy up to len bytes, return the number accepted. */
uint32_t bm_ring_put(bm_ring_t *r, const void *data, uint32_t len);
/* Consumer side: copy up to len bytes out, return the number copied. */
uint32_t bm_ring_get(bm_ring_t *r, void *data, uint32_t len);
/* Consumer side, zero copy: the largest contiguous readable block. */
uint32_t bm_ring_peek_contig(const bm_ring_t *r, const uint8_t **ptr);
void bm_ring_consume(bm_ring_t *r, uint32_t len);
/* Consumer side: drop everything. */
void bm_ring_flush(bm_ring_t *r);

#endif /* BM_RING_H */
