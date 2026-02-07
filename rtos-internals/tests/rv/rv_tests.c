/*
 * rv_tests.c - T-RV-01, T-RV-02, T-RV-03, T-RV-05 and T-RV-06 on QEMU virt
 * riscv32. One source, one test per build, selected with RV_TEST. The
 * portable primitives suite (T-RV-04) is tests/portable/primitives.c,
 * compiled unchanged.
 * @verifies TK-RV-01 TK-RV-02 TK-RV-03 TK-RV-04 TK-RV-06 TK-RV-07 TK-SCH-04
 */
#include "board.h"
#include "tk.h"
#include "tk_rv_board.h"
#include "ttest.h"

#define SW 512u
#define MTIME_LO (*(volatile uint32_t *)0x0200BFF8u)
#define MTIME_HI (*(volatile uint32_t *)0x0200BFFCu)

uint32_t tk_sched_tick_irqs(void);
__attribute__((unused)) static tk_tcb_t tcb[4];
__attribute__((unused)) static uint32_t stk[4][SW] __attribute__((aligned(16)));
static volatile uint32_t count[4], errors[4];

/* ---- T-RV-01: round robin on the machine timer ------------------------- */
__attribute__((unused)) static void spinner(void *arg)
{
    uint32_t i = (uint32_t)(uintptr_t)arg;
    uint32_t last = 0;
    for (;;) {
        count[i]++;
        if (tk_now() / 100u != last) {
            last = tk_now() / 100u;
            T_PRINT("task %u at tick %u\n", i, tk_now());
        }
    }
}

/* ---- T-RV-02: register integrity --------------------------------------- */
void rv_reg_check(const uint32_t pat[31], uint32_t out[31], uint32_t spin);

__attribute__((unused)) static void reg_task(void *arg)
{
    uint32_t i = (uint32_t)(uintptr_t)arg;
    uint32_t pat[31], out[31];
    for (uint32_t r = 0;; r++) {
        for (uint32_t k = 0; k < 31u; k++) {
            pat[k] = (i << 28) ^ (r * 2654435761u) ^ (k * 0x01010101u);
        }
        pat[30] = 0u; /* x31 is the spin counter and ends at 0 */
        rv_reg_check(pat, out, 300u + (r & 0xFFu) * 7u);
        for (uint32_t k = 0; k < 31u; k++) {
            if (k == 1u) {
                continue; /* x2 (sp) is not loaded from the pattern */
            }
            errors[i] += out[k] != pat[k];
        }
        count[i]++;
    }
}

/* ---- T-RV-03: yield paths --------------------------------------------- */
__attribute__((unused)) static void yielder(void *arg)
{
    uint32_t i = (uint32_t)(uintptr_t)arg;
    for (;;) {
        count[i]++;
        if (i == 0u) {
            tk_yield(); /* MSIP */
        } else {
            __asm volatile("ecall"); /* synchronous yield through the trap */
        }
    }
}

static void monitor(void *arg)
{
    (void)arg;
#if RV_TEST == 1
    tk_delay(500);
    T_PRINT("counts %u %u, switches %u %u\n", count[0], count[1], tcb[0].stats.switches_in,
            tcb[1].stats.switches_in);
    T_CHECK(count[0] > 0u && count[1] > 0u);
    T_CHECK(tcb[0].stats.switches_in >= 200u && tcb[1].stats.switches_in >= 200u);
    T_EQ(tk_rv_cause_count[0], tk_now());
#elif RV_TEST == 2
    while (tcb[0].stats.switches_in < 300u || tcb[2].stats.switches_in < 300u) {
        tk_delay(20);
    }
    for (int i = 0; i < 3; i++) {
        T_PRINT("task %d rounds %u errors %u switches %u\n", i, count[i], errors[i],
                tcb[i].stats.switches_in);
        T_EQ(errors[i], 0);
    }
#elif RV_TEST == 3
    tk_delay(50);
    T_PRINT("traps: timer %u, software %u, ecall %u, other %u\n", tk_rv_cause_count[0],
            tk_rv_cause_count[1], tk_rv_cause_count[2], tk_rv_cause_count[3]);
    T_CHECK(tk_rv_cause_count[0] >= 50u);
    T_CHECK(tk_rv_cause_count[1] > 100u);
    T_CHECK(tk_rv_cause_count[2] > 100u);
    T_EQ(tk_rv_cause_count[3], 0);
    T_CHECK(count[0] > 100u && count[1] > 100u);
#elif RV_TEST == 5
    /* mtime was set just below the 2^32 boundary before start. */
    uint64_t t0 = tk_rv_mtime();
    uint32_t k0 = tk_now(), irq0 = tk_sched_tick_irqs();
    tk_delay(200);
    uint64_t t1 = tk_rv_mtime();
    uint32_t ticks = tk_now() - k0, irqs = tk_sched_tick_irqs() - irq0;
    T_PRINT("mtime %08x%08x -> %08x%08x, ticks %u, timer traps %u\n", (uint32_t)(t0 >> 32),
            (uint32_t)t0, (uint32_t)(t1 >> 32), (uint32_t)t1, ticks, irqs);
    T_CHECK((t0 >> 32) == 0u && (t1 >> 32) == 1u); /* crossed the low-word wrap */
    T_EQ(ticks, 200);
    T_EQ(irqs, 200); /* no spurious and no lost tick */
    uint32_t mtime_ticks = (uint32_t)((t1 - t0) / 10000u);
    T_CHECK(mtime_ticks >= 199u && mtime_ticks <= 201u);
#elif RV_TEST == 6
    uint32_t irq0 = tk_sched_tick_irqs(), k0 = tk_now();
    uint64_t t0 = tk_rv_mtime();
    for (int i = 0; i < 10; i++) {
        tk_delay(100);
    }
    uint32_t ticks = tk_now() - k0, irqs = tk_sched_tick_irqs() - irq0;
    uint32_t ref = (uint32_t)((tk_rv_mtime() - t0) / 10000u);
    T_PRINT("tickless: %u ticks, %u timer traps, mtime says %u ticks\n", ticks, irqs, ref);
    T_EQ(ticks, 1000);
    T_CHECK(irqs * 10u < ticks);
    T_CHECK(ref >= 999u && ref <= 1001u);
#endif
    ttest_end();
}

uint32_t tk_sched_tick_irqs(void) { return tk_kstats()->tick_irqs; }

int main(void)
{
    board_init();
    static tk_tcb_t mon;
    static uint32_t mon_stack[SW] __attribute__((aligned(16)));
    tk_init();
#if RV_TEST == 1
    T_BEGIN("T-RV-01 boot and round robin");
    for (uint32_t i = 0; i < 2u; i++) {
        (void)tk_task_create(&tcb[i], i ? "b" : "a", spinner, (void *)(uintptr_t)i, stk[i], SW, 2);
    }
#elif RV_TEST == 2
    T_BEGIN("T-RV-02 register integrity");
    static const char *const n[3] = {"r0", "r1", "r2"};
    for (uint32_t i = 0; i < 3u; i++) {
        (void)tk_task_create(&tcb[i], n[i], reg_task, (void *)(uintptr_t)i, stk[i], SW, 2);
    }
#elif RV_TEST == 3
    T_BEGIN("T-RV-03 msip, ecall and timer traps");
    (void)tk_task_create(&tcb[0], "msip", yielder, (void *)0, stk[0], SW, 2);
    (void)tk_task_create(&tcb[1], "ecall", yielder, (void *)1, stk[1], SW, 2);
#elif RV_TEST == 5
    T_BEGIN("T-RV-05 mtimecmp across the low-word wrap");
    /* 50 ticks before mtime's low word wraps (ACLINT mtime is writable). */
    MTIME_LO = 0u;
    MTIME_HI = 0u;
    MTIME_LO = 0xFFFFFFFFu - 50u * 10000u;
#elif RV_TEST == 6
    T_BEGIN("T-RV-06 tickless on risc-v");
#endif
    (void)tk_task_create(&mon, "monitor", monitor, NULL, mon_stack, SW, 5);
    tk_start();
    return 0;
}
