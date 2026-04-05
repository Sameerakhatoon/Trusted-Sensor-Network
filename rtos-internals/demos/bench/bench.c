/*
 * bench.c - the same benchmark program on tk and on FreeRTOS (TK-CMP-02,
 * T-QEMU-12 on QEMU mps2-an386, T-HIL-10 on the Discovery).
 *
 *   switch: two equal-priority tasks yield to each other N times each; the
 *           time per switch is the elapsed time over 2N (one loop iteration
 *           of overhead per switch is included);
 *   sem:    a give from the controller (priority 2) to a task blocked on the
 *           semaphore at priority 3, timed from just before the give to the
 *           first instruction after the take returns;
 *   isr:    the same task woken by a give from a spare interrupt, timed from
 *           just before the interrupt is pended.
 *
 * Times come from the board's reference counter (board_ref_count: 25 MHz on
 * QEMU mps2-an386, the DWT cycle counter on the board). Under QEMU
 * -icount shift=0 one instruction takes 1 ns of virtual time, so the
 * nanosecond figures there are instruction counts: estimates of path length,
 * not hardware time.
 */
#include <stdint.h>

#include "bench_os.h"
#include "board.h"
#include "ttest.h"

#define N         1000u
#define BENCH_IRQ 21

static volatile uint32_t t0, acc_sem, acc_isr, mode, y_start, y_end, turn, alternations;

static uint32_t ns_per(uint32_t counts, uint32_t n)
{
    return (uint32_t)((uint64_t)counts * 1000000000ull / board_ref_hz() / n);
}

static void high_task(void)
{
    for (;;) {
        bos_take(BOS_SEM_WAKE);
        uint32_t t1 = board_ref_count();
        if (mode == 0u) {
            acc_sem += t1 - t0;
        } else {
            acc_isr += t1 - t0;
        }
    }
}

static void bench_isr(void) { bos_give_from_isr(BOS_SEM_WAKE); }

static void yield_a(void)
{
    y_start = board_ref_count();
    for (uint32_t i = 0; i < N; i++) {
        alternations += turn != 0u; /* the other task ran since our last turn */
        turn = 0;
        bos_yield();
    }
    bos_take(BOS_SEM_PARK); /* never given */
}

static void yield_b(void)
{
    for (uint32_t i = 0; i < N; i++) {
        alternations += turn != 1u;
        turn = 1;
        bos_yield();
    }
    y_end = board_ref_count();
    bos_give(BOS_SEM_DONE);
    bos_take(BOS_SEM_PARK);
}

static void controller(void)
{
    mode = 0;
    for (uint32_t i = 0; i < N; i++) {
        t0 = board_ref_count();
        bos_give(BOS_SEM_WAKE); /* the higher-priority task runs before this returns */
    }
    mode = 1;
    board_irq_set_handler(BENCH_IRQ, bench_isr);
    board_irq_setup(BENCH_IRQ, 0x60u); /* inside both kernels' syscall band */
    for (uint32_t i = 0; i < N; i++) {
        t0 = board_ref_count();
        board_irq_pend(BENCH_IRQ);
        __asm volatile("dsb\n isb" ::: "memory");
    }
    bos_take(BOS_SEM_DONE); /* the two priority-1 tasks run now */
    uint32_t sw = ns_per(y_end - y_start, 2u * N);
    uint32_t sem = ns_per(acc_sem, N);
    uint32_t isr = ns_per(acc_isr, N);
    T_PRINT("BENCH %s switch_ns %u sem_ns %u isr_ns %u (n %u, ref %u Hz)\n", bos_kernel, sw, sem,
            isr, N, board_ref_hz());
    T_PRINT("yield alternations %u of %u\n", alternations, 2u * N);
    /* every yield really switched; a tick's time-slice switch landing between
     * the bookkeeping and the yield costs one alternation */
    T_CHECK(alternations >= 2u * N - 10u);
    T_CHECK(sw > 0u && sw < 20000u);
    T_CHECK(sem > 0u && sem < 20000u);
    T_CHECK(isr > 0u && isr < 20000u);
    ttest_end();
}

int main(void)
{
    board_init();
    T_BEGIN("bench");
    bos_init();
    bos_task("high", high_task, 3);
    bos_task("ctrl", controller, 2);
    bos_task("ya", yield_a, 1);
    bos_task("yb", yield_b, 1);
    bos_start();
}
