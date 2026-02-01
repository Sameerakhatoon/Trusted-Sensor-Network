/*
 * test_ctx.c - T-QEMU-01 (integer register integrity) and, with
 * WITH_FP=1, T-QEMU-02 (FPU integrity under lazy stacking).
 *
 * Equal-priority tasks rotate on every tick; a periodic timer interrupt at an
 * unrelated period preempts them at arbitrary instructions and wakes a
 * higher-priority task through a semaphore. Every task loads its registers
 * with a pattern, spins, and checks that nothing changed. In the FP build the
 * interrupt and some tasks use s0..s31 and FPSCR, other tasks stay integer
 * only, and at the end each task's saved EXC_RETURN shows which frame type it
 * used (bit 4 clear = extended FP frame).
 * @verifies TK-CTX-01 TK-CTX-04 TK-CTX-05 TK-CTX-07 TK-SCH-03 TK-ISR-06
 */
#include "board.h"
#include "tk.h"
#include "tk_port.h"
#include "ttest.h"

#ifndef WITH_FP
#define WITH_FP 0
#endif
#define ROUNDS 400u
#define STACK_WORDS 512u

void reg_check(const uint32_t pat[14], uint32_t out[15], uint32_t spin);
void fp_check(const uint32_t pat[33], uint32_t out[33], uint32_t spin);

typedef struct {
    tk_tcb_t tcb;
    uint32_t stack[STACK_WORDS] __attribute__((aligned(32)));
    uint32_t seed;
    bool fp;
    volatile uint32_t rounds;
    volatile uint32_t errors;
} worker_t;

static worker_t w[4];
static tk_tcb_t hi_tcb, mon_tcb;
static uint32_t hi_stack[STACK_WORDS] __attribute__((aligned(32)));
static uint32_t mon_stack[STACK_WORDS] __attribute__((aligned(32)));
static tk_sem_t isr_sem;
static volatile uint32_t isr_runs, isr_errors, hi_runs, hi_errors;

static uint32_t mix(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    return x;
}

static uint32_t int_round(uint32_t seed, uint32_t spin)
{
    uint32_t pat[14], out[15];
    for (uint32_t i = 0; i < 13u; i++) {
        pat[i] = mix(seed + i);
    }
    pat[13] = mix(seed) & 0xF8000000u; /* N Z C V Q */
    reg_check(pat, out, spin);
    uint32_t bad = 0;
    for (uint32_t i = 0; i < 13u; i++) {
        bad += out[i] != pat[i];
    }
    bad += (out[13] & 0xF8000000u) != pat[13];
    bad += out[14] != 0u;
    return bad;
}

#if WITH_FP
static uint32_t fp_round(uint32_t seed, uint32_t spin)
{
    uint32_t pat[33], out[33];
    for (uint32_t i = 0; i < 32u; i++) {
        pat[i] = mix(seed * 33u + i) & 0x7F7FFFFFu; /* finite, no NaN canonicalising */
    }
    pat[32] = mix(seed) & 0xF3C00000u; /* NZCV, DN, FZ, RMode */
    fp_check(pat, out, spin);
    uint32_t bad = 0;
    for (uint32_t i = 0; i < 32u; i++) {
        bad += out[i] != pat[i];
    }
    bad += (out[32] & 0xF3C00000u) != pat[32];
    return bad;
}
#endif

static void worker(void *arg)
{
    worker_t *me = (worker_t *)arg;
    for (uint32_t r = 0;; r++) {
        uint32_t s = me->seed + r * 7919u;
        uint32_t spin = 200u + (mix(s) & 0x3FFu);
        uint32_t bad = int_round(s, spin);
#if WITH_FP
        if (me->fp) {
            bad += fp_round(s, spin);
        }
#endif
        me->errors += bad;
        me->rounds = r + 1u;
    }
}

/* Woken by the interrupt, preempts whichever worker is running. */
static void hi_task(void *arg)
{
    (void)arg;
    for (uint32_t r = 0;; r++) {
        (void)tk_sem_take(&isr_sem, TK_FOREVER);
        hi_errors += int_round(0xA0000000u + r, 50u);
#if WITH_FP
        hi_errors += fp_round(0xB0000000u + r, 50u);
#endif
        hi_runs++;
    }
}

static void timer_isr(void)
{
    uint32_t n = isr_runs++;
#if WITH_FP
    /* An FP-using ISR on top of a task whose FP state is live: the lazy
     * stacking path writes the task's s0..s15 before these loads land. */
    isr_errors += fp_round(0xC0000000u + n, 10u);
#else
    (void)n;
#endif
    bool woken = false;
    (void)tk_sem_give_from_isr(&isr_sem, &woken);
    tk_yield_from_isr(woken);
}

static void monitor(void *arg)
{
    (void)arg;
    uint32_t done = 0;
    while (!done) {
        tk_delay(50);
        done = 1;
        for (int i = 0; i < 4; i++) {
            done &= w[i].rounds >= ROUNDS && w[i].tcb.stats.switches_in >= 200u;
        }
    }
    board_periodic_stop();
    for (int i = 0; i < 4; i++) {
        T_PRINT("%s rounds=%u errors=%u switches=%u\n", w[i].tcb.name, w[i].rounds, w[i].errors,
                w[i].tcb.stats.switches_in);
        T_EQ(w[i].errors, 0);
        T_CHECK(w[i].tcb.stats.switches_in >= 200u);
        /* TK-CTX-04: the saved EXC_RETURN says which frame the task left with. */
        uint32_t exc_return = w[i].tcb.sp[8];
        T_PRINT("%s saved EXC_RETURN=%08x\n", w[i].tcb.name, exc_return);
        T_CHECK((exc_return & 0xFFFFFFE3u) == 0xFFFFFFE1u); /* thread, PSP */
        T_CHECK(((exc_return & 0x10u) == 0u) == w[i].fp);
    }
    T_PRINT("isr runs=%u errors=%u, hi runs=%u errors=%u\n", isr_runs, isr_errors, hi_runs,
            hi_errors);
    T_EQ(isr_errors, 0);
    T_EQ(hi_errors, 0);
    T_CHECK(hi_runs > 50u);
    tk_stats_dump(ttest_putc);
    ttest_end();
}

int main(void)
{
    board_init();
    T_BEGIN(WITH_FP ? "T-QEMU-02 fpu integrity under lazy stacking"
                    : "T-QEMU-01 register integrity");
    tk_init();
    static const char *const names[4] = {"w0", "w1", "w2", "w3"};
    for (int i = 0; i < 4; i++) {
        w[i].seed = 0x1000u * (uint32_t)(i + 1);
        w[i].fp = WITH_FP && (i % 2 == 1);
        (void)tk_task_create(&w[i].tcb, names[i], worker, &w[i], w[i].stack, STACK_WORDS, 3);
    }
    tk_sem_init(&isr_sem, 0, 1000);
    (void)tk_task_create(&hi_tcb, "hi", hi_task, NULL, hi_stack, STACK_WORDS, 5);
    (void)tk_task_create(&mon_tcb, "monitor", monitor, NULL, mon_stack, STACK_WORDS, 6);
    /* 25 MHz reference: a period prime to the 2500-cycle tick. */
    board_periodic_start(7919u, 0x60u, timer_isr);
    tk_start();
    return 0;
}
