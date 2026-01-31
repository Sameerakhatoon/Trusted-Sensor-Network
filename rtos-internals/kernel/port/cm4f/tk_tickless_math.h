/*
 * tk_tickless_math.h - the arithmetic of a tickless sleep on a 24-bit down
 * counter, kept free of registers so the host tests can check it (T-HOST-09).
 *
 * Terms: `per` is one tick in counter cycles; `cur` is the number of cycles
 * left in the tick that is running when the sleep starts; a sleep of n ticks
 * ends at the n-th tick boundary from now, i.e. after cur + (n - 1) * per
 * cycles. SysTick's reload register has 24 bits (ARMv7-M ARM B3.3), which
 * caps n.
 */
#ifndef TK_TICKLESS_MATH_H
#define TK_TICKLESS_MATH_H

#include <stdint.h>

#define TK_TL_MAX_RELOAD 0x00FFFFFFu

typedef struct {
    uint32_t ticks;  /* tick boundaries the sleep will cross */
    uint32_t reload; /* cycles to count down before the wake */
} tk_tl_plan_t;

typedef struct {
    uint32_t ticks;   /* whole tick boundaries crossed while asleep */
    uint32_t to_next; /* cycles from the wake to the next tick boundary */
} tk_tl_wake_t;

static inline tk_tl_plan_t tk_tl_plan(uint32_t n, uint32_t cur, uint32_t per)
{
    tk_tl_plan_t p;
    uint32_t max_n = 1u + (TK_TL_MAX_RELOAD - cur) / per;
    if (n > max_n) {
        n = max_n;
    }
    if (n == 0u) {
        n = 1u;
    }
    p.ticks = n;
    p.reload = cur + (n - 1u) * per;
    return p;
}

/* `remaining` is the counter value read at the wake. */
static inline tk_tl_wake_t tk_tl_elapsed(uint32_t reload, uint32_t remaining, uint32_t cur,
                                         uint32_t per)
{
    tk_tl_wake_t w;
    uint32_t elapsed = reload - remaining;
    if (elapsed < cur) {
        w.ticks = 0u;
        w.to_next = cur - elapsed;
    } else {
        uint32_t after = elapsed - cur;
        w.ticks = 1u + after / per;
        w.to_next = per - (after % per);
    }
    return w;
}

#endif
