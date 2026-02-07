/*
 * inversion.c - the priority inversion demonstration on tk (spec 6.28).
 *
 * L takes the lock and works 2 ms inside it; H requests the lock 0.5 ms
 * later; M becomes ready 0.2 ms after H blocks and runs 50 ms without the
 * lock (TA-INV-01). Run with the inheritance mutex, with a mutex whose
 * inheritance is switched off, and with the transitive chain H -> m2 (M1)
 * -> m1 (L). Times are in ticks of a 10 kHz tick (0.1 ms). The marker pin
 * is high while L holds the lock; the trace pins show the running task.
 *
 * Shared by T-QEMU-09 (QEMU, deterministic with -icount) and the board demo
 * that produces the T-LA-04 capture.
 */
#include "board.h"
#include "tk.h"
#include "ttest.h"

#define SW 384u
#define T_CS 20u     /* L's critical section: 2 ms */
#define T_H 5u       /* H asks 0.5 ms after L locked */
#define T_M_AFTER 2u /* M ready 0.2 ms after H blocked */
#define T_M_RUN 500u /* M runs 50 ms */

static tk_tcb_t l_tcb, m_tcb, h_tcb, d_tcb;
static uint32_t l_stack[SW] __attribute__((aligned(32)));
static uint32_t m_stack[SW] __attribute__((aligned(32)));
static uint32_t h_stack[SW] __attribute__((aligned(32)));
static uint32_t d_stack[SW] __attribute__((aligned(32)));
static tk_sem_t go_l, go_m, go_h, done;
static tk_mutex_t lock, lock2;
static volatile uint32_t t0, h_req, h_got, l_peak_prio, chain;

static void busy_until(uint32_t t)
{
    while ((int32_t)(tk_now() - t) < 0) {
    }
}

static void l_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)tk_sem_take(&go_l, TK_FOREVER);
        (void)tk_mutex_lock(&lock, TK_FOREVER);
        board_marker(true);
        t0 = tk_now();
        l_peak_prio = 0;
        (void)tk_sem_give(&go_h);
        (void)tk_sem_give(&go_m);
        uint32_t end = t0 + T_CS;
        while ((int32_t)(tk_now() - end) < 0) {
            if (l_tcb.eff_prio > l_peak_prio) {
                l_peak_prio = l_tcb.eff_prio;
            }
        }
        board_marker(false);
        (void)tk_mutex_unlock(&lock);
        (void)tk_sem_give(&done);
    }
}

/* M: in the chain variant it is M1, holding lock2 and waiting for lock. */
static void m_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)tk_sem_take(&go_m, TK_FOREVER);
        if (chain != 0u) {
            (void)tk_mutex_lock(&lock2, TK_FOREVER);
            (void)tk_mutex_lock(&lock, TK_FOREVER);
            (void)tk_mutex_unlock(&lock);
            (void)tk_mutex_unlock(&lock2);
        } else {
            tk_delay(T_H + T_M_AFTER);
            busy_until(tk_now() + T_M_RUN);
        }
        (void)tk_sem_give(&done);
    }
}

static void h_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)tk_sem_take(&go_h, TK_FOREVER);
        tk_delay(T_H);
        h_req = tk_now();
        tk_mutex_t *want = chain != 0u ? &lock2 : &lock;
        (void)tk_mutex_lock(want, TK_FOREVER);
        h_got = tk_now();
        (void)tk_mutex_unlock(want);
        (void)tk_sem_give(&done);
    }
}

static uint32_t run(bool pi, bool use_chain)
{
    tk_mutex_init(&lock, pi);
    tk_mutex_init(&lock2, pi);
    chain = use_chain ? 1u : 0u;
    (void)tk_sem_give(&go_l);
    for (int i = 0; i < 3; i++) {
        (void)tk_sem_take(&done, TK_FOREVER);
    }
    tk_delay(T_M_RUN + 50u); /* let the medium task finish its run */
    return h_got - h_req;
}

static void director(void *arg)
{
    (void)arg;
    uint32_t with_pi = run(true, false);
    uint32_t peak_pi = l_peak_prio;
    T_PRINT("inheritance on:  H blocked %u ticks (0.1 ms), L ran at priority %u\n", with_pi,
            peak_pi);
    uint32_t without = run(false, false);
    uint32_t peak_off = l_peak_prio;
    T_PRINT("inheritance off: H blocked %u ticks, L ran at priority %u\n", without, peak_off);
    uint32_t ch = run(true, true);
    T_PRINT("chain H->M1->L:  H blocked %u ticks, L peak priority %u\n", ch, l_peak_prio);
    /* TA-INV-03: bounded by L's remaining critical section (1.5 ms) plus overhead */
    T_CHECK(with_pi <= T_CS - T_H + 1u);
    T_EQ(peak_pi, 6);
    /* TA-INV-02: H waits at least for M's 50 ms run */
    T_CHECK(without >= T_M_RUN);
    T_EQ(peak_off, 2);
    /* TA-INV-04: L inherits H's priority through M1 */
    T_EQ(l_peak_prio, 6);
    T_CHECK(ch <= T_CS - T_H + 1u);
    ttest_end();
}

int inversion_main(void)
{
    T_BEGIN("tk_inversion");
    tk_init();
    tk_sem_init(&go_l, 0, 1);
    tk_sem_init(&go_m, 0, 1);
    tk_sem_init(&go_h, 0, 1);
    tk_sem_init(&done, 0, 3);
    (void)tk_task_create(&l_tcb, "L", l_task, NULL, l_stack, SW, 2);
    (void)tk_task_create(&m_tcb, "M", m_task, NULL, m_stack, SW, 4);
    (void)tk_task_create(&h_tcb, "H", h_task, NULL, h_stack, SW, 6);
    (void)tk_task_create(&d_tcb, "director", director, NULL, d_stack, SW, 8);
    tk_set_trace_id(&l_tcb, 1);
    tk_set_trace_id(&m_tcb, 2);
    tk_set_trace_id(&h_tcb, 3);
    tk_set_trace_id(&d_tcb, 4);
    tk_start();
    return 0;
}
