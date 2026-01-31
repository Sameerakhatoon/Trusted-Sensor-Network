/*
 * time.c - the kernel tick, delays and the tickless arithmetic (spec 6.3).
 *
 * The tick is a 32-bit counter that wraps after 49.7 days at 1 kHz. Every
 * comparison goes through tk_tick_before(), which subtracts and looks at the
 * sign (TK-TIM-03), so ordering stays correct across the wrap as long as no
 * two wake times are more than 2^31 ticks apart.
 */
#include "tk_internal.h"

uint32_t tk_now(void) { return tk_sched.tick; }

void tk_delay(uint32_t ticks)
{
    TK_ASSERT(!tk_port_in_isr());
    if (ticks == 0u) {
        tk_yield();
        return;
    }
    tk_crit_enter();
    tk_block(NULL, NULL, TK_WAIT_DELAY, ticks);
    tk_crit_exit();
}

/* Release at last + period, last + 2 period, ... with no cumulative drift
 * (TK-TIM-02): the next release is computed from the previous release, not
 * from the time the task happened to call. */
void tk_delay_until(uint32_t *last, uint32_t period)
{
    TK_ASSERT(!tk_port_in_isr());
    tk_crit_enter();
    uint32_t next = *last + period;
    uint32_t now = tk_sched.tick;
    *last = next;
    if (tk_tick_before(now, next)) {
        tk_block(NULL, NULL, TK_WAIT_DELAY, next - now);
    }
    tk_crit_exit();
}

/* Called by the port's tick interrupt with kernel interrupts masked, n = 1,
 * or by the tickless code with the number of whole ticks slept. */
bool tk_tick_announce(uint32_t n)
{
    bool sw = false;
    if (n == 0u) {
        return false;
    }
    while (n-- > 0u) {
        tk_sched.tick++;
        while (!tk_list_empty(&tk_sched.delay_list)) {
            tk_tcb_t *t = tk_list_first(&tk_sched.delay_list)->owner;
            if (tk_tick_before(tk_sched.tick, t->wake_tick)) {
                break;
            }
            uint8_t kind = t->wait_kind;
            void *obj = t->wait_obj;
            sw = tk_wake(t, kind == TK_WAIT_DELAY ? TK_OK : TK_TIMEOUT) || sw;
            if (kind == TK_WAIT_MUTEX) {
                tk_mutex_waiter_gone((tk_mutex_t *)obj); /* TK-MTX-05 */
            }
        }
        if (tk_sched.started) {
            /* Round robin among equals (TK-SCH-04). */
            tk_tcb_t *c = tk_current;
            if (c->state == TK_RUNNING) {
                if (c->slice_left > 1u) {
                    c->slice_left--;
                } else {
                    c->slice_left = (uint8_t)TK_SLICE_TICKS;
                    tk_list_t *l = &tk_sched.ready_list[c->eff_prio];
                    if (l->head.next->next != &l->head) { /* another equal is ready */
                        tk_ready_remove(c);
                        tk_ready_insert(c, false);
                        sw = true;
                    }
                }
            }
        }
    }
    return sw || tk_preempt_needed();
}

uint32_t tk_ticks_to_next_wake(void)
{
    if (tk_list_empty(&tk_sched.delay_list)) {
        return TK_FOREVER;
    }
    uint32_t w = tk_list_first(&tk_sched.delay_list)->owner->wake_tick;
    if (!tk_tick_before(tk_sched.tick, w)) {
        return 0u;
    }
    return w - tk_sched.tick;
}
