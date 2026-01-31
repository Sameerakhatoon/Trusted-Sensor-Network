/*
 * sched.c - fixed-priority preemptive scheduler with round robin (spec 6.2).
 *
 * Sources: ARMv7-M ARM B1.5 (exception model, for why switches are deferred
 * to a lowest-priority exception), spec sections 6.1 and 6.2, ADR-010.
 *
 * Design in one paragraph: every ready task sits in ready_list[eff_prio];
 * bit p of ready_map is set while that list is non-empty, so the highest
 * ready priority is 31 - clz(ready_map), one instruction on Cortex-M. The
 * running task stays at the head of its list. Yield and slice expiry rotate
 * the head to the tail; blocking removes the task; waking appends it at the
 * tail (FIFO among equals, TK-SCH-05). The idle task is always ready at
 * priority 0, so ready_map is never 0 and clz never sees a zero input.
 */
#include "tk_internal.h"

tk_sched_t tk_sched;
tk_tcb_t *volatile tk_current;

#ifndef TK_IDLE_STACK_WORDS
#define TK_IDLE_STACK_WORDS 160u
#endif

static tk_tcb_t idle_tcb;
static uint32_t idle_stack[TK_IDLE_STACK_WORDS] __attribute__((aligned(32)));

/* ---- lists ----------------------------------------------------------- */

void tk_list_init(tk_list_t *l)
{
    l->head.next = &l->head;
    l->head.prev = &l->head;
    l->head.owner = NULL;
}

static void insert_before(tk_list_node_t *pos, tk_list_node_t *n)
{
    n->next = pos;
    n->prev = pos->prev;
    pos->prev->next = n;
    pos->prev = n;
}

void tk_list_insert_tail(tk_list_t *l, tk_list_node_t *n) { insert_before(&l->head, n); }

void tk_list_insert_head(tk_list_t *l, tk_list_node_t *n) { insert_before(l->head.next, n); }

void tk_list_remove(tk_list_node_t *n)
{
    n->prev->next = n->next;
    n->next->prev = n->prev;
    n->next = NULL;
    n->prev = NULL;
}

void tk_list_insert_prio(tk_list_t *l, tk_list_node_t *n)
{
    tk_list_node_t *pos = l->head.next;
    while (pos != &l->head && pos->owner->eff_prio >= n->owner->eff_prio) {
        pos = pos->next;
    }
    insert_before(pos, n);
}

void tk_copy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n-- > 0u) {
        *d++ = *s++;
    }
}

/* ---- ready lists ------------------------------------------------------ */

uint32_t tk_highest_ready(void)
{
    TK_ASSERT(tk_sched.ready_map != 0u); /* idle is always ready */
    return 31u - (uint32_t)__builtin_clz(tk_sched.ready_map);
}

void tk_ready_insert(tk_tcb_t *t, bool at_head)
{
    tk_list_t *l = &tk_sched.ready_list[t->eff_prio];
    if (at_head) {
        tk_list_insert_head(l, &t->sched_node);
    } else {
        tk_list_insert_tail(l, &t->sched_node);
    }
    tk_sched.ready_map |= 1u << t->eff_prio;
}

void tk_ready_remove(tk_tcb_t *t)
{
    tk_list_remove(&t->sched_node);
    if (tk_list_empty(&tk_sched.ready_list[t->eff_prio])) {
        tk_sched.ready_map &= ~(1u << t->eff_prio);
    }
}

bool tk_preempt_needed(void)
{
    if (!tk_sched.started) {
        return false;
    }
    tk_tcb_t *c = tk_current;
    if (c->state != TK_RUNNING) {
        return true;
    }
    return tk_highest_ready() > c->eff_prio;
}

/* ---- blocking and waking ------------------------------------------------ */

static void delay_insert(tk_tcb_t *t)
{
    tk_list_t *l = &tk_sched.delay_list;
    tk_list_node_t *pos = l->head.next;
    while (pos != &l->head && !tk_tick_before(t->wake_tick, pos->owner->wake_tick)) {
        pos = pos->next;
    }
    insert_before(pos, &t->sched_node);
    t->on_delay = 1u;
}

/* TK_CRIT: runs inside a kernel critical section. */
void tk_block(tk_list_t *wait_list, void *obj, uint8_t kind, uint32_t timeout)
{
    tk_tcb_t *c = tk_current;
    TK_ASSERT(tk_sched.started);
    TK_ASSERT(!tk_port_in_isr());
    TK_ASSERT(c->state == TK_RUNNING);
    tk_ready_remove(c);
    c->state = TK_BLOCKED;
    c->wait_kind = kind;
    c->wait_obj = obj;
    c->wait_list = wait_list;
    c->wait_result = TK_PENDING;
    if (wait_list != NULL) {
        tk_list_insert_prio(wait_list, &c->wait_node);
    }
    if (timeout != TK_FOREVER) {
        TK_ASSERT(timeout < 0x80000000u);
        c->wake_tick = tk_sched.tick + timeout;
        delay_insert(c);
    }
    tk_port_yield();
}

/* TK_CRIT */
bool tk_wake(tk_tcb_t *t, int32_t result)
{
    if (tk_node_linked(&t->wait_node)) {
        tk_list_remove(&t->wait_node);
    }
    if (t->on_delay != 0u) {
        tk_list_remove(&t->sched_node);
        t->on_delay = 0u;
    }
    t->wait_result = result;
    t->wait_kind = TK_WAIT_NONE;
    t->wait_obj = NULL;
    t->wait_list = NULL;
    t->state = TK_READY;
    tk_ready_insert(t, false);
    if (!tk_sched.started) {
        return false;
    }
    return t->eff_prio > tk_current->eff_prio;
}

/* TK_CRIT */
void tk_set_eff_prio(tk_tcb_t *t, uint8_t prio)
{
    if (t->eff_prio == prio) {
        return;
    }
    if (t->state == TK_READY || t->state == TK_RUNNING) {
        tk_ready_remove(t);
        t->eff_prio = prio;
        /* The running task keeps the CPU among its new equals. */
        tk_ready_insert(t, t == tk_current);
    } else {
        t->eff_prio = prio;
        if (t->wait_list != NULL && tk_node_linked(&t->wait_node)) {
            tk_list_remove(&t->wait_node);
            tk_list_insert_prio(t->wait_list, &t->wait_node);
        }
    }
}

/* ---- the switch decision, called from PendSV / the trap / the simulator -- */

void tk_switch(void)
{
    tk_tcb_t *out = tk_current;

    if (out->state != TK_DEAD) {
#if TK_STACK_CANARY
        if (!tk_stack_canary_ok(out)) {
            tk_stack_overflow(out, TK_OVF_CANARY);
        } else
#endif
            if (out->sp < out->stack_base || out->sp >= out->stack_base + out->stack_words) {
            tk_stack_overflow(out, TK_OVF_SPRANGE);
        }
    }
    if (out->state == TK_RUNNING) {
        out->state = TK_READY;
    }

    tk_tcb_t *in = tk_list_first(&tk_sched.ready_list[tk_highest_ready()])->owner;
    in->state = TK_RUNNING;
    if (in != out) {
        in->slice_left = (uint8_t)TK_SLICE_TICKS;
        tk_stats_switch(out, in);
    }
    tk_current = in;
    tk_port_stack_guard(in);
    tk_port_trace_task(in->trace_id);
}

/* ---- idle -------------------------------------------------------------- */

__attribute__((weak)) void tk_idle_hook(void) {}

static void idle_entry(void *arg)
{
    (void)arg;
    for (;;) {
        tk_idle_hook();
#if TK_TICKLESS
        uint32_t n = tk_ticks_to_next_wake();
        if (n >= TK_TICKLESS_MIN_TICKS) {
            tk_port_tickless_sleep(n);
        } else {
            tk_port_idle_wait();
        }
#else
        tk_port_idle_wait();
#endif
    }
}

bool tk_tickless_ok(void) { return tk_sched.ready_map == 1u; }

/* ---- public task API ---------------------------------------------------- */

void tk_init(void)
{
    uint8_t *p = (uint8_t *)&tk_sched;
    for (uint32_t i = 0; i < sizeof tk_sched; i++) {
        p[i] = 0u;
    }
    for (uint32_t i = 0; i < TK_PRIO_LEVELS; i++) {
        tk_list_init(&tk_sched.ready_list[i]);
    }
    tk_list_init(&tk_sched.delay_list);
    tk_sched.k.sw_min = 0xFFFFFFFFu;
    tk_current = NULL;
    tk_evt_service_reset();
    (void)tk_task_create(&idle_tcb, "idle", idle_entry, NULL, idle_stack, TK_IDLE_STACK_WORDS,
                         TK_PRIO_IDLE);
}

int tk_task_create(tk_tcb_t *t, const char *name, tk_entry_t entry, void *arg, uint32_t *stack,
                   uint32_t words, uint8_t prio)
{
    if (tk_sched.started) {
        return TK_ERR_STARTED; /* non-goal: dynamic tasks after start */
    }
    TK_ASSERT(prio <= TK_PRIO_MAX);
    TK_ASSERT(prio != TK_PRIO_IDLE || t == &idle_tcb);
    TK_ASSERT(tk_sched.ntasks < TK_MAX_TASKS);
    TK_ASSERT(words >= 2u * (TK_CANARY_WORDS + TK_GUARD_WORDS) + 26u);

    uint8_t *p = (uint8_t *)t;
    for (uint32_t i = 0; i < sizeof *t; i++) {
        p[i] = 0u;
    }
    t->name = name;
    t->base_prio = prio;
    t->eff_prio = prio;
    t->stack_base = stack;
    t->stack_words = words;
    t->index = (uint8_t)tk_sched.ntasks;
    t->trace_id = (uint8_t)(tk_sched.ntasks < 7u ? tk_sched.ntasks : 7u);
    t->sched_node.owner = t;
    t->wait_node.owner = t;
    t->slice_left = (uint8_t)TK_SLICE_TICKS;
    tk_sched.tasks[tk_sched.ntasks++] = t;

    tk_stack_prepare(t);
    t->sp = tk_port_stack_init(stack + words, entry, arg);
    t->state = TK_READY;
    tk_ready_insert(t, false);
    return TK_OK;
}

void tk_set_trace_id(tk_tcb_t *t, uint8_t id) { t->trace_id = (uint8_t)(id & 7u); }

void tk_start(void)
{
    TK_ASSERT(!tk_sched.started);
    tk_evt_service_create();
    tk_sched.started = true;
    tk_tcb_t *first = tk_list_first(&tk_sched.ready_list[tk_highest_ready()])->owner;
    first->state = TK_RUNNING;
    first->stats.last_in = (uint32_t)tk_port_cycles();
    first->stats.switches_in = 1u;
    tk_current = first;
    tk_port_tick_init(TK_TICK_HZ);
    tk_port_stack_guard(first);
    tk_port_trace_task(first->trace_id);
    tk_port_start_first();
}

bool tk_is_started(void) { return tk_sched.started; }

tk_tcb_t *tk_self(void) { return tk_current; }

void tk_yield(void)
{
    TK_ASSERT(!tk_port_in_isr());
    tk_crit_enter();
    tk_tcb_t *c = tk_current;
    if (c->state == TK_RUNNING) {
        tk_ready_remove(c);
        tk_ready_insert(c, false); /* tail of its priority: TK-SCH-05 */
    }
    tk_port_yield();
    tk_crit_exit();
}

void tk_suspend(tk_tcb_t *t)
{
    tk_crit_enter();
    TK_ASSERT(t->state == TK_READY || t->state == TK_RUNNING);
    tk_ready_remove(t);
    t->state = TK_SUSPENDED;
    if (t == tk_current) {
        tk_port_yield();
    }
    tk_crit_exit();
}

void tk_resume(tk_tcb_t *t)
{
    tk_crit_enter();
    if (t->state == TK_SUSPENDED) {
        t->state = TK_READY;
        tk_ready_insert(t, false);
        if (tk_preempt_needed()) {
            tk_port_yield();
        }
    }
    tk_crit_exit();
}

void tk_task_retire(void)
{
    tk_tcb_t *c = tk_current;
    tk_print(tk_port_putc, "tk: task %s returned\n", c->name);
    tk_crit_enter();
    tk_ready_remove(c);
    c->state = TK_DEAD;
    tk_port_yield();
    tk_crit_exit();
}

void tk_task_exit(void)
{
    tk_task_retire();
    for (;;) {
        tk_port_idle_wait(); /* never reached on a hardware port */
    }
}

/* ---- critical sections ---------------------------------------------------- */

void tk_crit_enter(void) { tk_port_crit_enter(); }
void tk_crit_exit(void) { tk_port_crit_exit(); }
uint32_t tk_crit_enter_isr(void) { return tk_port_crit_enter_isr(); }
void tk_crit_exit_isr(uint32_t saved) { tk_port_crit_exit_isr(saved); }

void tk_yield_from_isr(bool woken)
{
    if (woken) {
        tk_port_yield_from_isr(true);
    }
}

/* ---- assertions ------------------------------------------------------------ */

__attribute__((weak)) void tk_assert_fail(const char *file, int line)
{
    tk_print(tk_port_putc, "tk: assert %s:%d\n", file, line);
    tk_port_fatal();
}

uint32_t tk_task_count(void) { return tk_sched.ntasks; }

tk_tcb_t *tk_task_at(uint32_t i) { return i < tk_sched.ntasks ? tk_sched.tasks[i] : NULL; }

const tk_kstats_t *tk_kstats(void) { return &tk_sched.k; }
