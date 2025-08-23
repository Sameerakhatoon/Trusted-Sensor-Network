/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Bounded heap for application experiments (BM-MEM-04, ADR-010).
 *
 * The heap lives in SRAM2 between __heap_start and __heap_limit (default
 * size 0). _sbrk never grows past the limit: it sets errno to ENOMEM and
 * returns (void *)-1, so an accidental malloc() shows up as a failure in
 * tests instead of silently running into other memory.
 */
#include "bm_sbrk.h"

#include <errno.h>

void *bm_heap_sbrk(bm_heap_t *h, ptrdiff_t incr)
{
    const uintptr_t cur = h->brk;
    if (incr < 0) {
        if ((uintptr_t)(-incr) > (cur - h->start)) {
            errno = EINVAL;
            return (void *)-1;
        }
    } else if ((uintptr_t)incr > (h->limit - cur)) {
        errno = ENOMEM;
        return (void *)-1;
    } else {
        /* fits */
    }
    h->brk = cur + (uintptr_t)incr;
    return (void *)cur;
}

#if !(defined(BM_HOST) && BM_HOST)
extern uint8_t __heap_start;
extern uint8_t __heap_limit;

static bm_heap_t s_heap = {0U, 0U, 0U};

void *_sbrk(ptrdiff_t incr);
void *_sbrk(ptrdiff_t incr)
{
    if (s_heap.start == 0U) {
        s_heap.start = (uintptr_t)&__heap_start;
        s_heap.brk = s_heap.start;
        s_heap.limit = (uintptr_t)&__heap_limit;
    }
    return bm_heap_sbrk(&s_heap, incr);
}
#endif
