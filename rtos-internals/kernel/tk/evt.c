/*
 * evt.c - event flag groups (spec 6.8).
 *
 * Setting bits can release any number of waiters, so the work is unbounded
 * in the number of tasks. An ISR must not do unbounded work, so
 * tk_evt_set_from_isr() only posts {group, bits} to a small ring and gives a
 * semaphore; a kernel service task at priority TK_SVC_PRIO performs the set
 * (TK-EVT-04). FreeRTOS makes the same choice and posts to its timer daemon
 * (xEventGroupSetBitsFromISR -> xTimerPendFunctionCallFromISR).
 */
#include "tk_internal.h"

void tk_evt_init(tk_evt_t *e)
{
    e->bits = 0u;
    tk_list_init(&e->waiters);
}

uint32_t tk_evt_get(const tk_evt_t *e) { return e->bits; }

static bool satisfied(uint32_t have, uint32_t want, uint8_t mode)
{
    if ((mode & TK_EVT_ALL) != 0u) {
        return (have & want) == want;
    }
    return (have & want) != 0u;
}

int tk_evt_wait(tk_evt_t *e, uint32_t bits, uint8_t mode, uint32_t timeout, uint32_t *out)
{
    TK_ASSERT(!tk_port_in_isr());
    if (bits == 0u || (bits & ~TK_EVT_USABLE_MASK) != 0u) {
        return TK_ERR_PARAM; /* TK-EVT-01: top 8 bits reserved */
    }
    tk_crit_enter();
    if (satisfied(e->bits, bits, mode)) {
        if (out != NULL) {
            *out = e->bits;
        }
        if ((mode & TK_EVT_CLEAR) != 0u) {
            e->bits &= ~bits;
        }
        tk_crit_exit();
        return TK_OK;
    }
    if (timeout == TK_NO_WAIT) {
        if (out != NULL) {
            *out = e->bits;
        }
        tk_crit_exit();
        return TK_TIMEOUT;
    }
    tk_tcb_t *self = tk_current;
    self->evt_bits = bits;
    self->evt_mode = mode;
    tk_block(&e->waiters, e, TK_WAIT_EVT, timeout);
    tk_crit_exit();
    /* On release evt_bits holds the group value that satisfied the wait. */
    if (out != NULL) {
        *out = self->evt_bits;
    }
    return self->wait_result;
}

/* TK_CRIT. Evaluate every waiter against the new value first, and only then
 * clear the bits consumed by clear-on-exit waiters, so two waiters on the
 * same bit both wake (TK-EVT-03). */
static bool set_locked(tk_evt_t *e, uint32_t bits)
{
    bool preempt = false;
    uint32_t clear = 0u;
    e->bits |= bits;
    tk_list_node_t *n = e->waiters.head.next;
    while (n != &e->waiters.head) {
        tk_list_node_t *next = n->next;
        tk_tcb_t *t = n->owner;
        if (satisfied(e->bits, t->evt_bits, t->evt_mode)) {
            if ((t->evt_mode & TK_EVT_CLEAR) != 0u) {
                clear |= t->evt_bits;
            }
            t->evt_bits = e->bits;
            preempt = tk_wake(t, TK_OK) || preempt;
        }
        n = next;
    }
    e->bits &= ~clear;
    return preempt;
}

int tk_evt_set(tk_evt_t *e, uint32_t bits)
{
    if ((bits & ~TK_EVT_USABLE_MASK) != 0u) {
        return TK_ERR_PARAM;
    }
    tk_crit_enter();
    if (set_locked(e, bits)) {
        tk_port_yield();
    }
    tk_crit_exit();
    return TK_OK;
}

int tk_evt_clear(tk_evt_t *e, uint32_t bits)
{
    tk_crit_enter();
    e->bits &= ~bits;
    tk_crit_exit();
    return TK_OK;
}

/* ---- deferred set from ISRs --------------------------------------------- */

#if TK_EVT_DEFER_DEPTH > 0u

typedef struct {
    tk_evt_t *e;
    uint32_t bits;
} evt_req_t;

static evt_req_t ring[TK_EVT_DEFER_DEPTH];
static uint32_t ring_head, ring_count;
static tk_sem_t svc_sem;
static tk_tcb_t svc_tcb;
#ifndef TK_SVC_STACK_WORDS
#define TK_SVC_STACK_WORDS 160u
#endif
static uint32_t svc_stack[TK_SVC_STACK_WORDS] __attribute__((aligned(32)));
static bool svc_used;

int tk_evt_set_from_isr(tk_evt_t *e, uint32_t bits, bool *woken)
{
    TK_ASSERT(tk_port_isr_prio_ok());
    TK_ASSERT(svc_used); /* the service task exists only if this API is linked */
    if ((bits & ~TK_EVT_USABLE_MASK) != 0u) {
        return TK_ERR_PARAM;
    }
    uint32_t saved = tk_crit_enter_isr();
    if (ring_count >= TK_EVT_DEFER_DEPTH) {
        tk_crit_exit_isr(saved);
        return TK_ERR_FULL; /* TK-EVT-05: never drop bits silently */
    }
    ring[(ring_head + ring_count) % TK_EVT_DEFER_DEPTH] = (evt_req_t){e, bits};
    ring_count++;
    tk_crit_exit_isr(saved);
    (void)tk_sem_give_from_isr(&svc_sem, woken);
    return TK_OK;
}

/* One pass of the service loop; exposed for the host tests. */
void tk_evt_service_run_once(void)
{
    for (;;) {
        tk_crit_enter();
        if (ring_count == 0u) {
            tk_crit_exit();
            return;
        }
        evt_req_t r = ring[ring_head];
        ring_head = (ring_head + 1u) % TK_EVT_DEFER_DEPTH;
        ring_count--;
        tk_crit_exit();
        (void)tk_evt_set(r.e, r.bits);
    }
}

static void svc_entry(void *arg)
{
    (void)arg;
    for (;;) {
        (void)tk_sem_take(&svc_sem, TK_FOREVER);
        tk_evt_service_run_once();
    }
}

void tk_evt_service_enable(void) { svc_used = true; }

void tk_evt_service_reset(void)
{
    svc_used = false;
    ring_head = 0u;
    ring_count = 0u;
}

void tk_evt_service_create(void)
{
    ring_head = 0u;
    ring_count = 0u;
    if (!svc_used) {
        return;
    }
    /* A large max so a burst of ISR posts never loses a wake-up. */
    tk_sem_init(&svc_sem, 0, 0x7FFFFFFF);
    (void)tk_task_create(&svc_tcb, "tk_svc", svc_entry, NULL, svc_stack, TK_SVC_STACK_WORDS,
                         (uint8_t)TK_SVC_PRIO);
}

#else
int tk_evt_set_from_isr(tk_evt_t *e, uint32_t bits, bool *woken)
{
    (void)e;
    (void)bits;
    (void)woken;
    return TK_ERR_PARAM;
}
void tk_evt_service_create(void) {}
void tk_evt_service_enable(void) {}
void tk_evt_service_reset(void) {}
void tk_evt_service_run_once(void) {}
#endif
