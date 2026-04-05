/*
 * primitives.c - the portable primitives suite. The same file runs on QEMU
 * mps2-an386 (T-QEMU-04), QEMU virt RISC-V (T-RV-04), Renode and the board
 * (demos/tk_primitives, T-HIL-11). It uses only the tk API and board.h.
 *
 * A director task at the top priority hands a step function to each helper
 * through a semaphore, waits for them, and compares the order of the marks
 * the helpers wrote with the order the scheduling rules predict.
 * @verifies TK-SCH-03 TK-SCH-04 TK-SEM-02 TK-MTX-02 TK-MTX-03 TK-MQ-02
 * @verifies TK-EVT-04 TK-ISR-04 TK-ISR-06
 */
#include "board.h"
#include "tk.h"
#include "ttest.h"

#define SW 384u
enum { HH = 0, HH2, MM, LL, LL2, NHELP };

typedef void (*step_fn)(void);

static tk_tcb_t help_tcb[NHELP], dir_tcb;
static uint32_t help_stack[NHELP][SW] __attribute__((aligned(32)));
static uint32_t dir_stack[SW] __attribute__((aligned(32)));
static tk_sem_t go[NHELP], done, s;
static tk_mutex_t m1, m2;
static tk_queue_t q;
static uint8_t q_store[4];
static tk_evt_t ev;
static step_fn fn[NHELP];
static char logbuf[64];
static volatile uint32_t nlog;
static volatile uint32_t flag, cnt_l, cnt_l2;

static void mark(char c)
{
    tk_crit_enter();
    if (nlog < sizeof logbuf - 1u) {
        logbuf[nlog++] = c;
        logbuf[nlog] = '\0';
    }
    tk_crit_exit();
}

static void mark_isr(char c)
{
    uint32_t saved = tk_crit_enter_isr();
    if (nlog < sizeof logbuf - 1u) {
        logbuf[nlog++] = c;
        logbuf[nlog] = '\0';
    }
    tk_crit_exit_isr(saved);
}

static void helper(void *arg)
{
    uint32_t i = (uint32_t)(uintptr_t)arg;
    for (;;) {
        (void)tk_sem_take(&go[i], TK_FOREVER);
        fn[i]();
        (void)tk_sem_give(&done);
    }
}

static bool streq(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

/* Run helpers in `who` (bit mask) and wait for `waits` completions. */
static void run_step(const char *name, uint32_t who, uint32_t waits, const char *expect)
{
    nlog = 0;
    logbuf[0] = '\0';
    for (uint32_t i = 0; i < NHELP; i++) {
        if ((who & (1u << i)) != 0u) {
            (void)tk_sem_give(&go[i]);
        }
    }
    for (uint32_t k = 0; k < waits; k++) {
        (void)tk_sem_take(&done, TK_FOREVER);
    }
    bool ok = expect == NULL || streq(logbuf, expect);
    T_PRINT("%s: %s (got \"%s\"%s%s%s)\n", ok ? "ok  " : "FAIL", name, logbuf,
            expect != NULL ? ", want \"" : "", expect != NULL ? expect : "",
            expect != NULL ? "\"" : "");
    if (expect != NULL) {
        T_CHECK(ok);
    }
}

/* ---- step 1: give from a task preempts at once ------------------------- */
static void s1_h(void)
{
    mark('h');
    (void)tk_sem_take(&s, TK_FOREVER);
    mark('H');
}
static void s1_l(void)
{
    mark('l');
    (void)tk_sem_give(&s);
    mark('L');
}

/* ---- step 2: give from an ISR switches at ISR exit ---------------------- */
static void isr_give(void)
{
    mark_isr('i');
    bool woken = false;
    (void)tk_sem_give_from_isr(&s, &woken);
    tk_yield_from_isr(woken);
}
static void s2_l(void)
{
    mark('l');
    board_irq_run(isr_give);
    mark('L');
}

/* ---- step 3: the tick preempts a spinning task ------------------------- */
static void s3_h(void)
{
    mark('h');
    tk_delay(2);
    mark('H');
    flag = 1;
}
static void s3_l(void)
{
    mark('l');
    while (flag == 0u) {
    }
    mark('L');
}

/* ---- step 4: waiters are woken by priority, FIFO among equals ----------- */
static void s4_a(void)
{
    (void)tk_sem_take(&s, TK_FOREVER);
    mark('A');
}
static void s4_b(void)
{
    (void)tk_sem_take(&s, TK_FOREVER);
    mark('B');
}
static void s4_c(void)
{
    (void)tk_sem_take(&s, TK_FOREVER);
    mark('C');
}
static void s4_g(void)
{
    for (int i = 0; i < 3; i++) {
        mark('g');
        (void)tk_sem_give(&s);
    }
}

/* ---- step 5: inheritance stops M from preempting the lock holder ------- */
static void s5_h(void)
{
    mark('h');
    (void)tk_mutex_lock(&m1, TK_FOREVER);
    mark('H');
    (void)tk_mutex_unlock(&m1);
}
static void s5_m(void) { mark('M'); }
static void s5_l(void)
{
    (void)tk_mutex_lock(&m1, TK_FOREVER);
    mark('l');
    (void)tk_sem_give(&go[HH]); /* H arrives and blocks on m1 */
    (void)tk_sem_give(&go[MM]); /* M is ready but below L's inherited 6 */
    mark(tk_self()->eff_prio == 6u ? 'P' : 'x');
    mark('u');
    (void)tk_mutex_unlock(&m1);
    mark('L');
}

/* ---- step 6: transitive inheritance through two mutexes ---------------- */
static void s6_m(void)
{
    (void)tk_mutex_lock(&m2, TK_FOREVER);
    (void)tk_mutex_lock(&m1, TK_FOREVER);
    mark('m');
    (void)tk_mutex_unlock(&m1);
    (void)tk_mutex_unlock(&m2);
    mark('M');
}
static void s6_h(void)
{
    (void)tk_mutex_lock(&m2, TK_FOREVER);
    mark('H');
    (void)tk_mutex_unlock(&m2);
}
static void s6_l(void)
{
    (void)tk_mutex_lock(&m1, TK_FOREVER);
    (void)tk_sem_give(&go[MM]); /* M takes m2, blocks on m1: L -> 4 */
    (void)tk_sem_give(&go[HH]); /* H blocks on m2: M -> 6, L -> 6 */
    mark(tk_self()->eff_prio == 6u ? 'T' : 'x');
    (void)tk_mutex_unlock(&m1);
    mark('L');
}

/* ---- step 7: queue, from a task and from an ISR ------------------------ */
static void s7_h(void)
{
    uint8_t v;
    for (int i = 0; i < 2; i++) {
        (void)tk_queue_recv(&q, &v, TK_FOREVER);
        mark((char)v);
    }
}
static void isr_send(void)
{
    uint8_t v = '2';
    bool woken = false;
    (void)tk_queue_send_from_isr(&q, &v, &woken);
    tk_yield_from_isr(woken);
}
static void s7_l(void)
{
    uint8_t v = '1';
    mark('l');
    (void)tk_queue_send(&q, &v, TK_FOREVER);
    board_irq_run(isr_send);
    mark('L');
}

/* ---- step 8: event flags set from an ISR through the service task ------ */
static void s8_h(void)
{
    uint32_t got = 0;
    (void)tk_evt_wait(&ev, 0x4u, TK_EVT_ANY | TK_EVT_CLEAR, TK_FOREVER, &got);
    mark(got == 0x4u ? 'E' : 'x');
}
static void isr_evt(void)
{
    bool woken = false;
    (void)tk_evt_set_from_isr(&ev, 0x4u, &woken);
    tk_yield_from_isr(woken);
}
static void s8_l(void)
{
    mark('l');
    board_irq_run(isr_evt);
    mark('L');
}

/* ---- step 9: round robin between two equal-priority spinners ------------ */
static void s9_l(void)
{
    uint32_t t0 = tk_now();
    while (tk_now() - t0 < 20u) {
        cnt_l++;
    }
}
static void s9_l2(void)
{
    uint32_t t0 = tk_now();
    while (tk_now() - t0 < 20u) {
        cnt_l2++;
    }
}

static void director(void *arg)
{
    (void)arg;
    fn[HH] = s1_h;
    fn[LL] = s1_l;
    run_step("1 give preempts", (1u << HH) | (1u << LL), 2, "hlHL");
    fn[LL] = s2_l;
    run_step("2 isr give switches at isr exit", (1u << HH) | (1u << LL), 2, "hliHL");
    fn[HH] = s3_h;
    fn[LL] = s3_l;
    flag = 0;
    run_step("3 tick preempts", (1u << HH) | (1u << LL), 2, "hlHL");
    fn[HH] = s4_a;
    fn[HH2] = s4_b;
    fn[MM] = s4_c;
    fn[LL] = s4_g;
    run_step("4 wake order", (1u << HH) | (1u << HH2) | (1u << MM) | (1u << LL), 4, "gAgBgC");
    fn[HH] = s5_h;
    fn[MM] = s5_m;
    fn[LL] = s5_l;
    run_step("5 priority inheritance", 1u << LL, 3, "lhPuHML");
    fn[HH] = s6_h;
    fn[MM] = s6_m;
    fn[LL] = s6_l;
    run_step("6 transitive inheritance", 1u << LL, 3, "TmHML");
    fn[HH] = s7_h;
    fn[LL] = s7_l;
    run_step("7 queue from task and isr", (1u << HH) | (1u << LL), 2, "l12L");
    fn[HH] = s8_h;
    fn[LL] = s8_l;
    run_step("8 deferred event set", (1u << HH) | (1u << LL), 2, "lEL");
    fn[LL] = s9_l;
    fn[LL2] = s9_l2;
    uint32_t sw_l = help_tcb[LL].stats.switches_in, sw_l2 = help_tcb[LL2].stats.switches_in;
    run_step("9 round robin", (1u << LL) | (1u << LL2), 2, NULL);
    uint32_t dl = help_tcb[LL].stats.switches_in - sw_l;
    uint32_t dl2 = help_tcb[LL2].stats.switches_in - sw_l2;
    T_PRINT("round robin: spins %u and %u, switches in %u and %u\n", cnt_l, cnt_l2, dl, dl2);
    T_CHECK(cnt_l > 0u && cnt_l2 > 0u);
    T_CHECK(dl >= 5u && dl2 >= 5u);
    tk_stats_dump(ttest_putc);
    ttest_end();
}

int primitives_main(void)
{
    static const char *const names[NHELP] = {"H", "H2", "M", "L", "L2"};
    static const uint8_t prios[NHELP] = {6, 6, 4, 2, 2};
    T_BEGIN("primitives suite");
    tk_init();
    tk_evt_service_enable();
    for (uint32_t i = 0; i < NHELP; i++) {
        tk_sem_init(&go[i], 0, 1);
        (void)tk_task_create(&help_tcb[i], names[i], helper, (void *)(uintptr_t)i, help_stack[i],
                             SW, prios[i]);
    }
    tk_sem_init(&done, 0, 16);
    tk_sem_init(&s, 0, 16);
    tk_mutex_init(&m1, true);
    tk_mutex_init(&m2, true);
    tk_queue_init(&q, q_store, 1, 4);
    tk_evt_init(&ev);
    (void)tk_task_create(&dir_tcb, "director", director, NULL, dir_stack, SW, 10);
    tk_start();
    return 0;
}
