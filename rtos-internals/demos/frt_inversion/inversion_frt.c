/*
 * inversion_frt.c - the priority inversion demonstration on FreeRTOS
 * V11.1.0, the same scenario as demos/tk_inversion (TA-INV-01, spec 6.28):
 * L takes the lock and works 2 ms inside it; H requests the lock 0.5 ms
 * later; M becomes ready 0.2 ms after H blocks and runs 50 ms without the
 * lock. Times are ticks of a 10 kHz tick (0.1 ms).
 *
 * Three runs:
 *   - a FreeRTOS mutex (priority inheritance);
 *   - a binary semaphore used as the lock (FreeRTOS mutexes always inherit,
 *     so this is how "inheritance off" is shown);
 *   - the chain H -> lock2 (held by M1) -> lock (held by L).
 * L samples its own priority while it holds the lock, so each run reports
 * the highest priority L ran at.
 *
 * Shared by the QEMU test (T-QEMU-09 counterpart) and the board demo that
 * produces the T-LA-03 capture.
 */
#include <stdbool.h>

#include "FreeRTOS.h"
#include "board.h"
#include "semphr.h"
#include "task.h"
#include "ttest.h"

#define SW 384u
#define T_CS 20u     /* L's critical section: 2 ms */
#define T_H 5u       /* H asks 0.5 ms after L locked */
#define T_M_AFTER 2u /* M ready 0.2 ms after H blocked */
#define T_M_RUN 500u /* M runs 50 ms */

#define P_L 1u
#define P_M 2u
#define P_H 3u
#define P_DIRECTOR 4u

static StaticTask_t l_tcb, m_tcb, h_tcb, d_tcb;
static StackType_t l_stack[SW], m_stack[SW], h_stack[SW], d_stack[SW];
static StaticSemaphore_t go_l_b, go_m_b, go_h_b, done_b, lock_b, lock2_b;
static SemaphoreHandle_t go_l, go_m, go_h, done, lock, lock2;
static volatile uint32_t t0, h_req, h_got, l_peak_prio, chain;

static void busy_until(uint32_t t)
{
    while ((int32_t)(xTaskGetTickCount() - t) < 0) {
    }
}

static void l_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)xSemaphoreTake(go_l, portMAX_DELAY);
        (void)xSemaphoreTake(lock, portMAX_DELAY);
        board_marker(true);
        t0 = xTaskGetTickCount();
        l_peak_prio = 0;
        (void)xSemaphoreGive(go_h);
        (void)xSemaphoreGive(go_m);
        uint32_t end = t0 + T_CS;
        while ((int32_t)(xTaskGetTickCount() - end) < 0) {
            UBaseType_t p = uxTaskPriorityGet(NULL);
            if (p > l_peak_prio) {
                l_peak_prio = p;
            }
        }
        board_marker(false);
        (void)xSemaphoreGive(lock);
        (void)xSemaphoreGive(done);
    }
}

/* M: in the chain variant it is M1, holding lock2 and waiting for lock. */
static void m_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)xSemaphoreTake(go_m, portMAX_DELAY);
        if (chain != 0u) {
            (void)xSemaphoreTake(lock2, portMAX_DELAY);
            (void)xSemaphoreTake(lock, portMAX_DELAY);
            (void)xSemaphoreGive(lock);
            (void)xSemaphoreGive(lock2);
        } else {
            vTaskDelay(T_H + T_M_AFTER);
            busy_until(xTaskGetTickCount() + T_M_RUN);
        }
        (void)xSemaphoreGive(done);
    }
}

static void h_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)xSemaphoreTake(go_h, portMAX_DELAY);
        vTaskDelay(T_H);
        h_req = xTaskGetTickCount();
        SemaphoreHandle_t want = chain != 0u ? lock2 : lock;
        (void)xSemaphoreTake(want, portMAX_DELAY);
        h_got = xTaskGetTickCount();
        (void)xSemaphoreGive(want);
        (void)xSemaphoreGive(done);
    }
}

static uint32_t run(bool pi, bool use_chain)
{
    if (pi) {
        lock = xSemaphoreCreateMutexStatic(&lock_b);
        lock2 = xSemaphoreCreateMutexStatic(&lock2_b);
    } else {
        lock = xSemaphoreCreateBinaryStatic(&lock_b); /* no inheritance */
        lock2 = xSemaphoreCreateBinaryStatic(&lock2_b);
        (void)xSemaphoreGive(lock);
        (void)xSemaphoreGive(lock2);
    }
    chain = use_chain ? 1u : 0u;
    (void)xSemaphoreGive(go_l);
    for (int i = 0; i < 3; i++) {
        (void)xSemaphoreTake(done, portMAX_DELAY);
    }
    vTaskDelay(T_M_RUN + 50u); /* let the medium task finish its run */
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
    uint32_t peak_ch = l_peak_prio;
    T_PRINT("chain H->M1->L:  H blocked %u ticks, L peak priority %u\n", ch, peak_ch);
    /* TA-INV-03: bounded by L's remaining critical section plus overhead */
    T_CHECK(with_pi <= T_CS - T_H + 1u);
    T_EQ(peak_pi, P_H);
    /* TA-INV-02: H waits at least for M's 50 ms run */
    T_CHECK(without >= T_M_RUN);
    T_EQ(peak_off, P_L);
    /* TA-INV-04 on FreeRTOS: inheritance goes one level only. H raises M1
     * (the holder of lock2), M1 raises L to M1's own priority, and L never
     * reaches H's (tk_inversion: L reaches H's priority through the chain).
     * H is still bounded here because no task at priority 2 competes with L. */
    T_EQ(peak_ch, P_M);
    T_CHECK(ch <= T_CS - T_H + 1u);
    ttest_end();
}

int main(void)
{
    board_init();
    T_BEGIN("frt_inversion");
    go_l = xSemaphoreCreateBinaryStatic(&go_l_b);
    go_m = xSemaphoreCreateBinaryStatic(&go_m_b);
    go_h = xSemaphoreCreateBinaryStatic(&go_h_b);
    done = xSemaphoreCreateCountingStatic(3, 0, &done_b);
    (void)xTaskCreateStatic(l_task, "L", SW, NULL, P_L, l_stack, &l_tcb);
    (void)xTaskCreateStatic(m_task, "M", SW, NULL, P_M, m_stack, &m_tcb);
    (void)xTaskCreateStatic(h_task, "H", SW, NULL, P_H, h_stack, &h_tcb);
    (void)xTaskCreateStatic(director, "director", SW, NULL, P_DIRECTOR, d_stack, &d_tcb);
    vTaskStartScheduler();
    for (;;) {
    }
}
