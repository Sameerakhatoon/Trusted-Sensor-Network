/*
 * tk_internal.h - data shared between the portable core files. Not part of
 * the public API.
 */
#ifndef TK_INTERNAL_H
#define TK_INTERNAL_H

#include "tk.h"
#include "tk_port.h"

typedef struct {
    uint32_t ready_map;                   /* bit p set when ready_list[p] is non-empty */
    tk_list_t ready_list[TK_PRIO_LEVELS]; /* running task stays at the head of its list */
    tk_list_t delay_list;                 /* sorted by wake_tick, wrap-safe */
    volatile uint32_t tick;
    bool started;
    uint32_t ntasks;
    tk_tcb_t *tasks[TK_MAX_TASKS];        /* static registry (ADR-007) */
    tk_kstats_t k;
} tk_sched_t;

extern tk_sched_t tk_sched;

/* ---- list primitives ---------------------------------------------------- */
void tk_list_init(tk_list_t *l);
static inline bool tk_list_empty(const tk_list_t *l) { return l->head.next == &l->head; }
static inline tk_list_node_t *tk_list_first(tk_list_t *l) { return l->head.next; }
static inline bool tk_node_linked(const tk_list_node_t *n) { return n->next != NULL; }
void tk_list_insert_tail(tk_list_t *l, tk_list_node_t *n);
void tk_list_insert_head(tk_list_t *l, tk_list_node_t *n);
void tk_list_remove(tk_list_node_t *n);
/* Insert by descending eff_prio of the owner, after equals (FIFO among equals). */
void tk_list_insert_prio(tk_list_t *l, tk_list_node_t *n);

/* Wrap-safe tick comparison (TK-TIM-03): true when a is before b. */
static inline bool tk_tick_before(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }

/* ---- scheduler internals (all called inside a critical section) ------- */
uint32_t tk_highest_ready(void);
void tk_ready_insert(tk_tcb_t *t, bool at_head);
void tk_ready_remove(tk_tcb_t *t);
/* Make a blocked task ready with the given result; true if it should preempt. */
bool tk_wake(tk_tcb_t *t, int32_t result);
/* Block the running task on an optional wait queue with a timeout. */
void tk_block(tk_list_t *wait_list, void *obj, uint8_t kind, uint32_t timeout);
/* Change a task's effective priority, moving it in whatever list it is on. */
void tk_set_eff_prio(tk_tcb_t *t, uint8_t prio);
/* True when a ready task outranks the running one. */
bool tk_preempt_needed(void);
/* Body of tk_task_exit without the final loop (host tests call it). */
void tk_task_retire(void);
/* Byte copy without depending on libc. */
void tk_copy(void *dst, const void *src, uint32_t n);

/* Called from time.c when a mutex waiter times out (TK-MTX-05). */
void tk_mutex_waiter_gone(tk_mutex_t *m);
/* Deferred event service task setup, from evt.c (TK-EVT-04). */
void tk_evt_service_create(void);
void tk_evt_service_reset(void);
/* Stack painting at create time, from stack.c. */
void tk_stack_prepare(tk_tcb_t *t);
/* Per-switch accounting, from stats.c. */
void tk_stats_switch(tk_tcb_t *out, tk_tcb_t *in);

#define TK_CRIT_ENTER() tk_crit_enter()
#define TK_CRIT_EXIT()  tk_crit_exit()

#endif /* TK_INTERNAL_H */
