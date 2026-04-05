/*
 * queue.c - fixed-size message queues copied by value (spec 6.7).
 *
 * Two shortcuts keep the critical sections short and make every blocking
 * call complete by hand-off, which is also what lets the host simulation test
 * the blocking paths:
 *  - a sender that finds a receiver waiting copies straight into the
 *    receiver's buffer (its wait_buf) and skips the ring;
 *  - a receiver that frees a slot while a sender waits moves that sender's
 *    item into the ring and wakes it, so the sender never has to retry.
 * Items are limited to TK_QUEUE_MAX_ITEM bytes; bigger data travels as
 * pointers to pool blocks.
 */
#include "tk_internal.h"

void tk_queue_init(tk_queue_t *q, void *storage, uint16_t item_size, uint16_t len)
{
    TK_ASSERT(item_size > 0u && item_size <= TK_QUEUE_MAX_ITEM && len > 0u);
    q->buf = (uint8_t *)storage;
    q->item_size = item_size;
    q->len = len;
    q->head = 0u;
    q->count = 0u;
    tk_list_init(&q->senders);
    tk_list_init(&q->receivers);
}

uint16_t tk_queue_count(const tk_queue_t *q) { return q->count; }

static void ring_put(tk_queue_t *q, const void *item, bool front)
{
    uint16_t slot;
    if (front) {
        q->head = (uint16_t)(q->head == 0u ? q->len - 1u : q->head - 1u);
        slot = q->head;
    } else {
        slot = (uint16_t)((q->head + q->count) % q->len);
    }
    tk_copy(&q->buf[(uint32_t)slot * q->item_size], item, q->item_size);
    q->count++;
}

static void ring_get(tk_queue_t *q, void *item)
{
    tk_copy(item, &q->buf[(uint32_t)q->head * q->item_size], q->item_size);
    q->head = (uint16_t)((q->head + 1u) % q->len);
    q->count--;
}

/* TK_CRIT. Returns TK_OK or TK_ERR_FULL; *preempt says a woken task outranks
 * the caller. */
static int send_locked(tk_queue_t *q, const void *item, bool front, bool *preempt)
{
    if (!tk_list_empty(&q->receivers)) {
        tk_tcb_t *r = tk_list_first(&q->receivers)->owner;
        tk_copy(r->wait_buf, item, q->item_size);
        *preempt = tk_wake(r, TK_OK);
        return TK_OK;
    }
    if (q->count < q->len) {
        ring_put(q, item, front);
        return TK_OK;
    }
    return TK_ERR_FULL;
}

/* TK_CRIT. Returns TK_OK or TK_ERR_EMPTY. */
static int recv_locked(tk_queue_t *q, void *item, bool *preempt)
{
    if (q->count == 0u) {
        return TK_ERR_EMPTY;
    }
    ring_get(q, item);
    if (!tk_list_empty(&q->senders)) {
        tk_tcb_t *s = tk_list_first(&q->senders)->owner;
        ring_put(q, s->wait_buf, s->q_front != 0u);
        *preempt = tk_wake(s, TK_OK);
    }
    return TK_OK;
}

static int send_common(tk_queue_t *q, const void *item, uint32_t timeout, bool front)
{
    TK_ASSERT(!tk_port_in_isr());
    bool preempt = false;
    tk_crit_enter();
    int rc = send_locked(q, item, front, &preempt);
    if (rc == TK_OK) {
        if (preempt) {
            tk_port_yield();
        }
        tk_crit_exit();
        return TK_OK;
    }
    if (timeout == TK_NO_WAIT) {
        tk_crit_exit();
        return TK_ERR_FULL;
    }
    tk_tcb_t *self = tk_current;
    self->wait_buf = (void *)(uintptr_t)item; /* read only, while blocked */
    self->q_front = front ? 1u : 0u;
    tk_block(&q->senders, q, TK_WAIT_QSEND, timeout);
    tk_crit_exit();
    return self->wait_result;
}

int tk_queue_send(tk_queue_t *q, const void *item, uint32_t timeout)
{
    return send_common(q, item, timeout, false);
}

int tk_queue_send_front(tk_queue_t *q, const void *item, uint32_t timeout)
{
    return send_common(q, item, timeout, true);
}

int tk_queue_recv(tk_queue_t *q, void *item, uint32_t timeout)
{
    TK_ASSERT(!tk_port_in_isr());
    bool preempt = false;
    tk_crit_enter();
    int rc = recv_locked(q, item, &preempt);
    if (rc == TK_OK) {
        if (preempt) {
            tk_port_yield();
        }
        tk_crit_exit();
        return TK_OK;
    }
    if (timeout == TK_NO_WAIT) {
        tk_crit_exit();
        return TK_ERR_EMPTY;
    }
    tk_tcb_t *self = tk_current;
    self->wait_buf = item;
    tk_block(&q->receivers, q, TK_WAIT_QRECV, timeout);
    tk_crit_exit();
    return self->wait_result;
}

int tk_queue_send_from_isr(tk_queue_t *q, const void *item, bool *woken)
{
    TK_ASSERT(tk_port_isr_prio_ok());
    bool preempt = false;
    uint32_t saved = tk_crit_enter_isr();
    int rc = send_locked(q, item, false, &preempt);
    tk_crit_exit_isr(saved);
    if (woken != NULL && preempt) {
        *woken = true;
    }
    return rc;
}

int tk_queue_recv_from_isr(tk_queue_t *q, void *item, bool *woken)
{
    TK_ASSERT(tk_port_isr_prio_ok());
    bool preempt = false;
    uint32_t saved = tk_crit_enter_isr();
    int rc = recv_locked(q, item, &preempt);
    tk_crit_exit_isr(saved);
    if (woken != NULL && preempt) {
        *woken = true;
    }
    return rc;
}
