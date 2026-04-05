/*
 * stack.c - stack painting, canaries and the overflow policy (spec 6.9).
 *
 * Layout of every task stack, lowest address first:
 *
 *   stack_base + 0  .. + 7   canary words: seed ^ task index (TK-STK-02)
 *   stack_base + 8  .. + 15  guard words: the MPU no-access region on CM4F
 *                            (TK-STK-03); painted like the rest elsewhere
 *   stack_base + 16 .. top   usable stack, painted 0xA5A5A5A5 (TK-STK-01)
 *
 * The ARMv7-M Cortex-M4 has no PSPLIM (that register arrived with ARMv8-M),
 * so these three software and MPU layers stand in for it; the design text in
 * docs/design/stack-protection.md compares them.
 */
#include "tk_internal.h"

static uint32_t canary_seed = 0x6B5A3C1Fu;

void tk_stack_set_seed(uint32_t seed) { canary_seed = seed; }

static uint32_t canary_value(const tk_tcb_t *t) { return canary_seed ^ (uint32_t)t->index; }

void tk_stack_prepare(tk_tcb_t *t)
{
#if TK_STACK_GUARD
    /* The MPU region is 32 bytes and must be aligned to its size. */
    TK_ASSERT(((uintptr_t)t->stack_base & 31u) == 0u);
#endif
    for (uint32_t i = 0; i < t->stack_words; i++) {
        t->stack_base[i] = TK_STACK_PAINT;
    }
#if TK_STACK_CANARY
    for (uint32_t i = 0; i < TK_CANARY_WORDS; i++) {
        t->stack_base[i] = canary_value(t);
    }
#endif
}

bool tk_stack_canary_ok(const tk_tcb_t *t)
{
#if TK_STACK_CANARY
    for (uint32_t i = 0; i < TK_CANARY_WORDS; i++) {
        if (t->stack_base[i] != canary_value(t)) {
            return false;
        }
    }
#else
    (void)t;
#endif
    return true;
}

/* Minimum free words ever seen: count painted words from the first usable
 * word upwards. The guard words are never written by a healthy task, so
 * they are excluded from the usable size. */
uint32_t tk_stack_hwm(const tk_tcb_t *t)
{
    uint32_t i = TK_CANARY_WORDS + TK_GUARD_WORDS;
    uint32_t free_words = 0u;
    while (i < t->stack_words && t->stack_base[i] == TK_STACK_PAINT) {
        free_words++;
        i++;
    }
    return free_words;
}

uint32_t tk_msp_hwm(void)
{
    uint32_t *lo = NULL;
    uint32_t *hi = NULL;
    tk_port_msp_region(&lo, &hi);
    uint32_t free_words = 0u;
    for (uint32_t *p = lo; p < hi && *p == TK_STACK_PAINT; p++) {
        free_words++;
    }
    return free_words;
}

__attribute__((weak)) void tk_overflow_hook(tk_tcb_t *t, uint32_t how)
{
    (void)t;
    (void)how;
}

/* TK_CRIT. Kill the task and keep the rest of the system running
 * (TK-STK-04). The task is removed from whatever list holds it. */
void tk_stack_overflow(tk_tcb_t *t, uint32_t how)
{
    tk_sched.k.overflows++;
    if (t->state == TK_READY || t->state == TK_RUNNING) {
        tk_ready_remove(t);
    } else if (t->state == TK_BLOCKED) {
        if (tk_node_linked(&t->wait_node)) {
            tk_list_remove(&t->wait_node);
        }
        if (t->on_delay != 0u) {
            tk_list_remove(&t->sched_node);
            t->on_delay = 0u;
        }
    }
    t->state = TK_DEAD;
    tk_print(tk_port_putc, "tk: stack overflow in %s (%s)\n", t->name,
             how == TK_OVF_CANARY ? "canary" : (how == TK_OVF_GUARD ? "mpu guard" : "sp range"));
    tk_overflow_hook(t, how);
}
