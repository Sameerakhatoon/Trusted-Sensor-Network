/*
 * test_basepri.c - T-QEMU-05: an interrupt at priority 2 (0x20) runs inside a
 * kernel critical section, one at priority 6 (0x60) waits for its end;
 * nesting at task level keeps the mask until the outermost exit; ISR-level
 * sections restore the previous BASEPRI exactly.
 * @verifies TK-ISR-01 TK-ISR-02 TK-ISR-03 TK-CTX-08
 */
#include "board.h"
#include "tk.h"
#include "tk_board.h"
#include "ttest.h"

#define IRQ_FAST 3 /* priority 0x20: zero-latency band, never masked */
#define IRQ_SLOW 4 /* priority 0x60: kernel-aware */
#define IRQ_LATE 5 /* priority 0x50: kernel band, above the slow ISR */

static tk_tcb_t t_tcb;
static uint32_t t_stack[512] __attribute__((aligned(32)));
static volatile uint32_t fast_runs, slow_runs, late_runs, late_in_slow_crit, fast_in_slow_crit;
static volatile uint32_t basepri_seen_in_slow, basepri_after_restore;

static uint32_t get_basepri(void)
{
    uint32_t v;
    __asm volatile("mrs %0, basepri" : "=r"(v));
    return v;
}

static void fast_isr(void) { fast_runs++; }
static void late_isr(void) { late_runs++; }

static void slow_isr(void)
{
    slow_runs++;
    basepri_seen_in_slow = get_basepri();
    uint32_t saved = tk_crit_enter_isr();
    uint32_t f0 = fast_runs, l0 = late_runs;
    board_irq_pend(IRQ_FAST); /* above the mask: preempts at once */
    board_irq_pend(IRQ_LATE); /* would preempt this ISR, but is masked */
    __asm volatile("dsb\n isb");
    fast_in_slow_crit = fast_runs - f0;
    late_in_slow_crit = late_runs - l0;
    tk_crit_exit_isr(saved);
    basepri_after_restore = get_basepri();
}

static void task(void *arg)
{
    (void)arg;
    board_irq_set_handler(IRQ_FAST, fast_isr);
    board_irq_set_handler(IRQ_SLOW, slow_isr);
    board_irq_set_handler(IRQ_LATE, late_isr);
    board_irq_setup(IRQ_FAST, 0x20);
    board_irq_setup(IRQ_SLOW, 0x60);
    board_irq_setup(IRQ_LATE, 0x50);

    tk_crit_enter();
    T_EQ(get_basepri(), 0x50);
    tk_crit_enter(); /* nested */
    board_irq_pend(IRQ_FAST);
    board_irq_pend(IRQ_SLOW);
    __asm volatile("dsb\n isb");
    T_EQ(fast_runs, 1); /* TK-ISR-03: priority 2 is never masked */
    T_EQ(slow_runs, 0); /* priority 6 is deferred */
    tk_crit_exit();
    T_EQ(get_basepri(), 0x50); /* still inside the outer section */
    T_EQ(slow_runs, 0);
    tk_crit_exit();
    __asm volatile("dsb\n isb");
    T_EQ(get_basepri(), 0);
    T_EQ(slow_runs, 1); /* taken as soon as the mask dropped */

    /* Inside the slow ISR: its own section masks the late IRQ, not the fast one. */
    T_EQ(basepri_seen_in_slow, 0);
    T_EQ(fast_in_slow_crit, 1);
    T_EQ(late_in_slow_crit, 0);
    T_EQ(basepri_after_restore, 0);
    T_EQ(late_runs, 1);
    T_EQ(fast_runs, 2);
    ttest_end();
}

int main(void)
{
    board_init();
    T_BEGIN("T-QEMU-05 basepri critical sections");
    tk_init();
    (void)tk_task_create(&t_tcb, "t", task, NULL, t_stack, 512, 5);
    tk_start();
    return 0;
}
