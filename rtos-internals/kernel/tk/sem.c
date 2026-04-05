/*
 * sem.c - counting semaphores (spec 6.5).
 *
 * A give with a waiter hands the token straight to the highest-priority
 * waiter (TK-SEM-02) instead of incrementing the count and letting the
 * waiter retake it; otherwise a higher-priority task that runs first could
 * steal the token in between. Semaphores have no owner and therefore no
 * priority inheritance (TK-SEM-04): the inversion demo shows the cost.
 */
#include "tk_internal.h"

void tk_sem_init(tk_sem_t *s, int32_t initial, int32_t max)
{
    TK_ASSERT(max > 0 && initial >= 0 && initial <= max);
    s->count = initial;
    s->max = max;
    tk_list_init(&s->waiters);
}

int tk_sem_take(tk_sem_t *s, uint32_t timeout)
{
    TK_ASSERT(!tk_port_in_isr()); /* TK-ISR-05: blocking API from an ISR */
    tk_crit_enter();
    if (s->count > 0) {
        s->count--;
        tk_crit_exit();
        return TK_OK;
    }
    if (timeout == TK_NO_WAIT) {
        tk_crit_exit();
        return TK_TIMEOUT;
    }
    tk_tcb_t *self = tk_current;
    tk_block(&s->waiters, s, TK_WAIT_SEM, timeout);
    tk_crit_exit(); /* the switch happens here on a hardware port */
    return self->wait_result;
}

/* TK_CRIT: common body of the task and ISR gives. */
static int sem_give_locked(tk_sem_t *s, bool *preempt)
{
    if (!tk_list_empty(&s->waiters)) {
        tk_tcb_t *t = tk_list_first(&s->waiters)->owner;
        *preempt = tk_wake(t, TK_OK);
        return TK_OK;
    }
    if (s->count >= s->max) {
        return TK_ERR_FULL;
    }
    s->count++;
    return TK_OK;
}

int tk_sem_give(tk_sem_t *s)
{
    bool preempt = false;
    tk_crit_enter();
    int rc = sem_give_locked(s, &preempt);
    if (preempt) {
        tk_port_yield();
    }
    tk_crit_exit();
    return rc;
}

int tk_sem_give_from_isr(tk_sem_t *s, bool *woken)
{
    TK_ASSERT(tk_port_isr_prio_ok());
    bool preempt = false;
    uint32_t saved = tk_crit_enter_isr();
    int rc = sem_give_locked(s, &preempt);
    tk_crit_exit_isr(saved);
    if (woken != NULL && preempt) {
        *woken = true;
    }
    return rc;
}
