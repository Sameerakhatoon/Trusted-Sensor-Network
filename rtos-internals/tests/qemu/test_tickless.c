/*
 * test_tickless.c - T-QEMU-10: with TK_TICKLESS=1, a mostly idle system takes
 * far fewer tick interrupts than ticks pass, the kernel tick stays within
 * 1 tick per 1000 of an independent reference timer (TK-TIM-05), and an
 * interrupt that readies a task during a suppressed period gets it running
 * at once (TK-TIM-07).
 * @verifies TK-TIM-04 TK-TIM-05 TK-TIM-07 TK-SCH-06
 */
#include "board.h"
#include "tk.h"
#include "tk_board.h"
#include "ttest.h"

#define SW 384u

static tk_tcb_t sleeper_tcb, waker_tcb;
static uint32_t sleeper_stack[SW] __attribute__((aligned(32)));
static uint32_t waker_stack[SW] __attribute__((aligned(32)));
static tk_sem_t s;
static volatile uint32_t isr_ref, isr_tick, task_ref, task_tick, wakes;

static void isr(void)
{
    isr_ref = board_ref_count();
    isr_tick = tk_now();
    bool woken = false;
    (void)tk_sem_give_from_isr(&s, &woken);
    tk_yield_from_isr(woken);
}

static void waker(void *arg)
{
    (void)arg;
    for (;;) {
        (void)tk_sem_take(&s, TK_FOREVER);
        task_ref = board_ref_count();
        task_tick = tk_now();
        wakes++;
    }
}

static void sleeper(void *arg)
{
    (void)arg;
    uint32_t per_tick = board_ref_hz() / TK_TICK_HZ;
    uint32_t irq0 = tk_kstats()->tick_irqs;
    uint32_t ref0 = board_ref_count();
    uint32_t tick0 = tk_now();
    for (int i = 0; i < 20; i++) {
        tk_delay(50);
    }
    uint32_t ticks = tk_now() - tick0;
    uint32_t ref_ticks = (board_ref_count() - ref0) / per_tick;
    uint32_t irqs = tk_kstats()->tick_irqs - irq0;
    T_PRINT("slept %u ticks (reference %u), tick interrupts %u, sleeps %u, suppressed %u\n",
            ticks, ref_ticks, irqs, tk_kstats()->tickless_sleeps, tk_kstats()->ticks_suppressed);
    T_PRINT("last wake ICSR %08x\n", tk_port_tl_wake_icsr);
    T_EQ(ticks, 1000);
    /* TK-TIM-05 is checked by tickless_compare.cmake: QEMU's CMSDK timer and
     * its SysTick do not run at the ratio the board files state (see
     * docs/emulator-vs-hardware.md), so the tickless build is compared with
     * the ticking control build against the same reference instead. */
    T_PRINT("REFERENCE %u\n", ref_ticks);
#if TK_TICKLESS
    T_CHECK(irqs * 10u < ticks); /* at least 10x fewer interrupts */
#else
    T_CHECK(irqs >= ticks); /* control run: one interrupt per tick */
#endif

    /* An unrelated interrupt during a long sleep readies a task. */
    board_periodic_start(per_tick * 137u + 1234u, 0x60, isr);
    tk_delay(300);
    board_periodic_stop();
    T_CHECK(wakes >= 1u);
    T_PRINT("isr at tick %u, task ran at tick %u, latency %u reference counts\n", isr_tick,
            task_tick, task_ref - isr_ref);
    T_EQ(task_tick, isr_tick);                 /* same tick: not delayed to the next */
    T_CHECK(task_ref - isr_ref < per_tick);    /* TK-TIM-07 */
    ttest_end();
}

int main(void)
{
    board_init();
    T_BEGIN("T-QEMU-10 tickless idle");
    tk_init();
    tk_sem_init(&s, 0, 8);
    (void)tk_task_create(&sleeper_tcb, "sleeper", sleeper, NULL, sleeper_stack, SW, 3);
    (void)tk_task_create(&waker_tcb, "waker", waker, NULL, waker_stack, SW, 5);
    tk_start();
    return 0;
}
