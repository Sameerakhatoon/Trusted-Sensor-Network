/*
 * tk.h - public API of the tk teaching kernel.
 *
 * Written from the ARMv7-M Architecture Reference Manual (DDI 0403E) and
 * section 6 of the repo 3 specification. The core (the C files in kernel/tk) has no
 * assembly and touches no register; everything machine specific is behind the
 * port contract in tk_port.h.
 */
#ifndef TK_H
#define TK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tk_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- return codes ------------------------------------------------------ */
enum {
    TK_OK = 0,
    TK_TIMEOUT = -1,
    TK_ERR_FULL = -2,
    TK_ERR_EMPTY = -3,
    TK_ERR_NOT_OWNER = -4,
    TK_ERR_DEADLOCK = -5,
    TK_ERR_STARTED = -6,
    TK_ERR_PARAM = -7,
    TK_DELETED = -8,
    /* Seen only on the host simulation port, where a blocking call cannot
     * really block: the call has queued the task and the final result will be
     * written into tcb->wait_result when it is woken. */
    TK_PENDING = -100
};

/* Timeout values, in ticks. */
#define TK_NO_WAIT 0u
#define TK_FOREVER 0xFFFFFFFFu

/* ---- task states and wait kinds ---------------------------------------- */
enum { TK_READY = 0, TK_RUNNING, TK_BLOCKED, TK_SUSPENDED, TK_DEAD };
enum {
    TK_WAIT_NONE = 0,
    TK_WAIT_DELAY,
    TK_WAIT_SEM,
    TK_WAIT_MUTEX,
    TK_WAIT_QSEND,
    TK_WAIT_QRECV,
    TK_WAIT_EVT
};

/* Event wait modes (TK-EVT-02); TK_EVT_CLEAR may be or-ed with either. */
#define TK_EVT_ANY         0x00u
#define TK_EVT_ALL         0x01u
#define TK_EVT_CLEAR       0x02u
#define TK_EVT_USABLE_MASK 0x00FFFFFFu

/* ---- lists ------------------------------------------------------------- */
typedef struct tk_list_node {
    struct tk_list_node *next;
    struct tk_list_node *prev;
    struct tk_tcb *owner; /* the task this node belongs to */
} tk_list_node_t;

/* Circular doubly linked list with a sentinel node. */
typedef struct {
    tk_list_node_t head;
} tk_list_t;

/* ---- task control block ------------------------------------------------ */
typedef struct {
    uint64_t run_cycles;     /* TK-MEAS-01 */
    uint32_t switches_in;    /* times this task was switched in */
    uint32_t job_cycles;     /* cycles accumulated in the current job */
    uint32_t max_job_cycles; /* longest job seen (tk_job_end) */
    uint32_t last_in;        /* cycle stamp of the last switch-in */
} tk_task_stats_t;

struct tk_mutex;

typedef struct tk_tcb {
    uint32_t *sp;              /* MUST be first: saved stack pointer (asm uses offset 0) */
    uint8_t base_prio;         /* assigned priority, 0..31, higher = more urgent */
    uint8_t eff_prio;          /* effective priority after inheritance */
    uint8_t state;             /* TK_READY, TK_RUNNING, ... */
    uint8_t trace_id;          /* 0..7, written to the trace pins on switch-in */
    tk_list_node_t sched_node; /* ready list or delay list */
    tk_list_node_t wait_node;  /* wait queue of a primitive */
    uint32_t wake_tick;        /* valid while on the delay list */
    void *wait_obj;            /* object blocked on, for inheritance chains */
    tk_list_t *wait_list;      /* wait queue the task sits in, for re-sorting */
    int32_t wait_result;       /* TK_OK, TK_TIMEOUT, ... */
    uint32_t evt_bits;         /* event request, then the bits that released it */
    void *wait_buf;            /* queue item source or destination */
    uint8_t evt_mode;          /* TK_EVT_ANY / ALL / CLEAR */
    uint8_t wait_kind;         /* TK_WAIT_* */
    uint8_t slice_left;        /* round robin ticks left */
    uint8_t index;             /* registry index, used by the canary */
    uint8_t q_front;           /* blocked sender wants the head of the queue */
    uint8_t on_delay;          /* sched_node is on the delay list */
    uint8_t pad[2];
    struct tk_mutex *held; /* singly linked list of mutexes held */
    uint32_t *stack_base;  /* lowest address */
    uint32_t stack_words;
    const char *name;
    tk_task_stats_t stats;
} tk_tcb_t;

/* ---- primitives -------------------------------------------------------- */
typedef struct {
    int32_t count;
    int32_t max;
    tk_list_t waiters; /* priority ordered, FIFO among equals */
} tk_sem_t;

typedef struct tk_mutex {
    tk_tcb_t *owner;
    uint16_t recursion;
    uint8_t pi_enabled; /* 0 builds a "no inheritance" mutex for the demo */
    uint8_t pad;
    tk_list_t waiters;          /* priority ordered */
    struct tk_mutex *next_held; /* owner's held list */
} tk_mutex_t;

typedef struct {
    uint8_t *buf;
    uint16_t item_size;
    uint16_t len;  /* capacity in items */
    uint16_t head; /* index of the oldest item */
    uint16_t count;
    tk_list_t senders;
    tk_list_t receivers;
} tk_queue_t;

typedef struct {
    uint32_t bits;
    tk_list_t waiters;
} tk_evt_t;

/* ---- kernel-wide statistics -------------------------------------------- */
typedef struct {
    uint32_t sw_count; /* PendSV switches measured */
    uint32_t sw_min;   /* cycles from PendSV entry to bx lr (TK-MEAS-02) */
    uint32_t sw_max;
    uint64_t sw_sum;
    uint32_t ticks_suppressed; /* tickless: ticks announced in bulk */
    uint32_t tickless_sleeps;
    uint32_t tick_irqs; /* tick interrupts actually taken */
    uint32_t overflows; /* stack overflows detected */
} tk_kstats_t;

typedef void (*tk_entry_t)(void *arg);
typedef void (*tk_putc_t)(char c);

/* ---- tasks and scheduler (6.2) ----------------------------------------- */
void tk_init(void);
int tk_task_create(tk_tcb_t *t, const char *name, tk_entry_t entry, void *arg, uint32_t *stack,
                   uint32_t words, uint8_t prio);
void tk_start(void);
void tk_yield(void);
void tk_suspend(tk_tcb_t *t);
void tk_resume(tk_tcb_t *t);
tk_tcb_t *tk_self(void);
bool tk_is_started(void);
void tk_set_trace_id(tk_tcb_t *t, uint8_t id);

/* ---- time (6.3) -------------------------------------------------------- */
uint32_t tk_now(void);
void tk_delay(uint32_t ticks);
void tk_delay_until(uint32_t *last, uint32_t period);

/* ---- critical sections (6.4) ------------------------------------------- */
void tk_crit_enter(void);
void tk_crit_exit(void);
uint32_t tk_crit_enter_isr(void);
void tk_crit_exit_isr(uint32_t saved);
void tk_yield_from_isr(bool woken);

/* ---- semaphores (6.5) -------------------------------------------------- */
void tk_sem_init(tk_sem_t *s, int32_t initial, int32_t max);
int tk_sem_take(tk_sem_t *s, uint32_t timeout);
int tk_sem_give(tk_sem_t *s);
int tk_sem_give_from_isr(tk_sem_t *s, bool *woken);

/* ---- mutex with priority inheritance (6.6) ----------------------------- */
void tk_mutex_init(tk_mutex_t *m, bool pi_enabled);
int tk_mutex_lock(tk_mutex_t *m, uint32_t timeout);
int tk_mutex_unlock(tk_mutex_t *m);

/* ---- queues (6.7) ------------------------------------------------------ */
void tk_queue_init(tk_queue_t *q, void *storage, uint16_t item_size, uint16_t len);
int tk_queue_send(tk_queue_t *q, const void *item, uint32_t timeout);
int tk_queue_send_front(tk_queue_t *q, const void *item, uint32_t timeout);
int tk_queue_recv(tk_queue_t *q, void *item, uint32_t timeout);
int tk_queue_send_from_isr(tk_queue_t *q, const void *item, bool *woken);
int tk_queue_recv_from_isr(tk_queue_t *q, void *item, bool *woken);
uint16_t tk_queue_count(const tk_queue_t *q);

/* ---- event flags (6.8) ------------------------------------------------- */
void tk_evt_init(tk_evt_t *e);
int tk_evt_wait(tk_evt_t *e, uint32_t bits, uint8_t mode, uint32_t timeout, uint32_t *out);
int tk_evt_set(tk_evt_t *e, uint32_t bits);
int tk_evt_clear(tk_evt_t *e, uint32_t bits);
uint32_t tk_evt_get(const tk_evt_t *e);
int tk_evt_set_from_isr(tk_evt_t *e, uint32_t bits, bool *woken);
/* Create the deferred-set service task at tk_start (call before tk_start). */
void tk_evt_service_enable(void);
/* Drain the deferred ring once (the service task's loop body). */
void tk_evt_service_run_once(void);

/* ---- stack checks (6.9) ------------------------------------------------ */
uint32_t tk_stack_hwm(const tk_tcb_t *t); /* minimum free words ever seen */
bool tk_stack_canary_ok(const tk_tcb_t *t);
void tk_stack_set_seed(uint32_t seed); /* per-boot random canary base */
uint32_t tk_msp_hwm(void);             /* TK-STK-07, port supplies the region */

/* Called by the kernel when it finds an overflow; marks the task dead. */
void tk_stack_overflow(tk_tcb_t *t, uint32_t how);
#define TK_OVF_CANARY  1u
#define TK_OVF_GUARD   2u
#define TK_OVF_SPRANGE 3u

/* Application hook called after a task is killed by an overflow (weak). */
void tk_overflow_hook(tk_tcb_t *t, uint32_t how);

/* ---- measurement (6.10) ------------------------------------------------ */
void tk_job_begin(void);
void tk_job_end(void);
const tk_kstats_t *tk_kstats(void);
void tk_stats_dump(tk_putc_t out);
uint32_t tk_task_count(void);
tk_tcb_t *tk_task_at(uint32_t i);
void tk_print(tk_putc_t out, const char *fmt, ...);

/* ---- assertions ---------------------------------------------------------- */
void tk_assert_fail(const char *file, int line);
#if TK_ASSERT_ENABLE
#define TK_ASSERT(c)                                                                               \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            tk_assert_fail(__FILE__, __LINE__);                                                    \
        }                                                                                          \
    } while (0)
#else
#define TK_ASSERT(c) ((void)0)
#endif

#ifdef __cplusplus
}
#endif

#endif /* TK_H */
