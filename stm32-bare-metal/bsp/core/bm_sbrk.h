/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BM_SBRK_H
#define BM_SBRK_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uintptr_t start; /* __heap_start */
    uintptr_t brk;   /* current break */
    uintptr_t limit; /* __heap_limit, never exceeded */
} bm_heap_t;

/* Pure core of _sbrk (UT-HEAP-01): returns the old break, or (void *)-1
 * with errno ENOMEM when the request would pass the limit. */
void *bm_heap_sbrk(bm_heap_t *h, ptrdiff_t incr);

#endif /* BM_SBRK_H */
