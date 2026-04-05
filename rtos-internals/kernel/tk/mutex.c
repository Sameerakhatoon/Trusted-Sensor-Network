/*
 * mutex.c - mutex with transitive priority inheritance (spec 6.6).
 *
 * Source: L. Sha, R. Rajkumar, J. P. Lehoczky, "Priority Inheritance
 * Protocols", IEEE Trans. Computers 39(9), 1990, the basic inheritance
 * protocol without the ceiling.
 *
 * Rules implemented:
 *  - a blocked locker raises the owner to its own effective priority, and the
 *    raise follows the chain owner -> mutex it waits for -> that owner, up to
 *    TK_PI_MAX_DEPTH links (TK-MTX-02, TK-MTX-03);
 *  - on unlock the releaser drops to max(base, top waiter of every mutex it
 *    still holds) (TK-MTX-04), not only when the last mutex is released as
 *    FreeRTOS does;
 *  - when a waiter times out the owner is recomputed at once (TK-MTX-05).
 */
#include "tk_internal.h"

void tk_mutex_init(tk_mutex_t *m, bool pi_enabled)
{
    m->owner = NULL;
    m->recursion = 0u;
    m->pi_enabled = pi_enabled ? 1u : 0u;
    m->next_held = NULL;
    tk_list_init(&m->waiters);
}

static void held_push(tk_tcb_t *t, tk_mutex_t *m)
{
    m->next_held = t->held;
    t->held = m;
}

static void held_remove(tk_tcb_t *t, tk_mutex_t *m)
{
    tk_mutex_t **pp = &t->held;
    while (*pp != NULL && *pp != m) {
        pp = &(*pp)->next_held;
    }
    TK_ASSERT(*pp == m);
    *pp = m->next_held;
    m->next_held = NULL;
}

/* The priority a task deserves from what it holds: its base priority, or the
 * best waiter of any inheritance mutex it owns. O(held), each lookup O(1)
 * because wait queues are priority ordered. */
static uint8_t deserved_prio(const tk_tcb_t *t)
{
    uint8_t p = t->base_prio;
    for (const tk_mutex_t *m = t->held; m != NULL; m = m->next_held) {
        if (m->pi_enabled != 0u && !tk_list_empty(&m->waiters)) {
            uint8_t w = m->waiters.head.next->owner->eff_prio;
            if (w > p) {
                p = w;
            }
        }
    }
    return p;
}

/* Recompute t and then everything downstream of it in the chain. Used both to
 * raise and to lower, so one routine serves lock, unlock and timeout. */
static void pi_update_chain(tk_tcb_t *t)
{
    for (uint32_t depth = 0; t != NULL && depth <= TK_PI_MAX_DEPTH; depth++) {
        uint8_t p = deserved_prio(t);
        if (p == t->eff_prio) {
            return;
        }
        tk_set_eff_prio(t, p);
        if (t->state != TK_BLOCKED || t->wait_kind != TK_WAIT_MUTEX) {
            return;
        }
        tk_mutex_t *next = (tk_mutex_t *)t->wait_obj;
        if (next->pi_enabled == 0u) {
            return;
        }
        t = next->owner;
    }
}

/* Walk owner -> waited mutex -> owner. Returns true if `self` would close a
 * cycle or the chain is longer than TK_PI_MAX_DEPTH (TK-MTX-03). */
static bool would_deadlock(const tk_mutex_t *m, const tk_tcb_t *self)
{
    const tk_tcb_t *o = m->owner;
    for (uint32_t depth = 0; o != NULL; depth++) {
        if (o == self || depth >= TK_PI_MAX_DEPTH) {
            return true;
        }
        if (o->state != TK_BLOCKED || o->wait_kind != TK_WAIT_MUTEX) {
            return false;
        }
        o = ((const tk_mutex_t *)o->wait_obj)->owner;
    }
    return false;
}

int tk_mutex_lock(tk_mutex_t *m, uint32_t timeout)
{
    TK_ASSERT(!tk_port_in_isr()); /* TK-MTX-06 */
    tk_crit_enter();
    tk_tcb_t *self = tk_current;
    if (m->owner == NULL) {
        m->owner = self;
        m->recursion = 1u;
        held_push(self, m);
        tk_crit_exit();
        return TK_OK;
    }
    if (m->owner == self) {
        TK_ASSERT(m->recursion < 0xFFFFu);
        m->recursion++;
        tk_crit_exit();
        return TK_OK;
    }
    if (timeout == TK_NO_WAIT) {
        tk_crit_exit();
        return TK_TIMEOUT;
    }
    if (would_deadlock(m, self)) {
        tk_crit_exit();
        return TK_ERR_DEADLOCK;
    }
    tk_block(&m->waiters, m, TK_WAIT_MUTEX, timeout);
    if (m->pi_enabled != 0u) {
        pi_update_chain(m->owner); /* raise before the switch happens */
    }
    tk_crit_exit();
    return self->wait_result;
}

int tk_mutex_unlock(tk_mutex_t *m)
{
    TK_ASSERT(!tk_port_in_isr());
    tk_crit_enter();
    tk_tcb_t *self = tk_current;
    if (m->owner != self) {
        tk_crit_exit();
        return TK_ERR_NOT_OWNER;
    }
    if (--m->recursion > 0u) {
        tk_crit_exit();
        return TK_OK;
    }
    held_remove(self, m);
    if (!tk_list_empty(&m->waiters)) {
        /* Hand the mutex to the best waiter directly. */
        tk_tcb_t *w = tk_list_first(&m->waiters)->owner;
        (void)tk_wake(w, TK_OK);
        m->owner = w;
        m->recursion = 1u;
        held_push(w, m);
        pi_update_chain(w); /* w may now inherit from the remaining waiters */
    } else {
        m->owner = NULL;
    }
    pi_update_chain(self); /* TK-MTX-04: drop to what is still deserved */
    if (tk_preempt_needed()) {
        tk_port_yield();
    }
    tk_crit_exit();
    return TK_OK;
}

/* TK_CRIT: a waiter left m's queue by timeout; its owner may deserve less. */
void tk_mutex_waiter_gone(tk_mutex_t *m)
{
    if (m->pi_enabled != 0u && m->owner != NULL) {
        pi_update_chain(m->owner);
    }
}
