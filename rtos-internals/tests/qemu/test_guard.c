/*
 * test_guard.c - T-QEMU-07: the MPU guard stops a runaway recursion at the
 * faulting store, MemManage kills only that task, and the others keep
 * running; and the stacking-fault case, where the hardware's own exception
 * entry pushes into the guard (MMFSR.MSTKERR, MMFAR not valid).
 * @verifies TK-STK-03 TK-STK-04 TK-STK-06
 */
#include "board.h"
#include "tk.h"
#include "tk_board.h"
#include "ttest.h"

#define SW 256u
#define IRQ_POKE 9

static tk_tcb_t rec_tcb, stk_tcb, alive_tcb, mon_tcb;
static uint32_t rec_stack[SW] __attribute__((aligned(32)));
static uint32_t stk_stack[SW] __attribute__((aligned(32)));
static uint32_t alive_stack[SW] __attribute__((aligned(32)));
static uint32_t mon_stack[SW] __attribute__((aligned(32)));
static volatile uint32_t alive_count, depth;
static volatile uint32_t mmfsr[2], how[2], nkill;
static tk_tcb_t *volatile killed[2];

void tk_overflow_hook(tk_tcb_t *t, uint32_t h)
{
    if (nkill < 2u) {
        killed[nkill] = t;
        how[nkill] = h;
        mmfsr[nkill] = tk_port_last_mmfsr;
        nkill++;
    }
}

__attribute__((noinline)) static uint32_t recurse(uint32_t n)
{
    volatile uint32_t pad[3];
    pad[0] = n;
    depth = n;
    if (n == 0xFFFFFFFFu) {
        return 0u; /* never reached; keeps -Winfinite-recursion quiet */
    }
    return recurse(n + 1u) + pad[0]; /* not a tail call: the frame stays */
}

static void rec_task(void *arg)
{
    (void)arg;
    tk_delay(2);
    (void)recurse(0);
}

static void poke_isr(void) {}

/* Put SP 8 bytes above the guard and take an interrupt: exception entry
 * pushes 32 bytes, the lower 24 into the guard. */
static void stk_task(void *arg)
{
    (void)arg;
    tk_delay(4);
    uint32_t sp = (uint32_t)(uintptr_t)(stk_tcb.stack_base + TK_CANARY_WORDS + TK_GUARD_WORDS) + 8u;
    __asm volatile("mov sp, %0\n"
                   "str %1, [%2]\n"
                   "dsb\n isb\n"
                   "1: b 1b\n" ::"r"(sp),
                   "r"(1u << IRQ_POKE), "r"(0xE000E200u)
                   : "memory");
}

static void alive(void *arg)
{
    (void)arg;
    for (;;) {
        alive_count++;
        tk_delay(1);
    }
}

static void monitor(void *arg)
{
    (void)arg;
    board_irq_set_handler(IRQ_POKE, poke_isr);
    board_irq_setup(IRQ_POKE, 0x60);
    tk_delay(20);
    uint32_t before = alive_count;
    tk_delay(10);
    T_EQ(nkill, 2);
    T_CHECK(killed[0] == &rec_tcb);
    T_EQ(how[0], TK_OVF_GUARD);
    T_EQ(mmfsr[0] & 0x82u, 0x82u); /* DACCVIOL with MMFAR valid: the store itself */
    T_PRINT("recursion reached depth %u before the guard\n", depth);
    T_CHECK(killed[1] == &stk_tcb);
    T_EQ(mmfsr[1] & 0x10u, 0x10u); /* MSTKERR: fault while stacking */
    T_EQ(mmfsr[1] & 0x80u, 0u);    /* MMFAR not valid in that case */
    T_EQ(rec_tcb.state, TK_DEAD);
    T_EQ(stk_tcb.state, TK_DEAD);
    T_CHECK(alive_count >= before + 8u); /* the rest kept running */
    T_EQ(tk_kstats()->overflows, 2);
    T_CHECK(tk_stack_canary_ok(&alive_tcb));
    ttest_end();
}

int main(void)
{
    board_init();
    T_BEGIN("T-QEMU-07 mpu guard");
    tk_init();
    (void)tk_task_create(&rec_tcb, "recurse", rec_task, NULL, rec_stack, SW, 3);
    (void)tk_task_create(&stk_tcb, "stacking", stk_task, NULL, stk_stack, SW, 3);
    (void)tk_task_create(&alive_tcb, "alive", alive, NULL, alive_stack, SW, 4);
    (void)tk_task_create(&mon_tcb, "monitor", monitor, NULL, mon_stack, SW, 6);
    tk_start();
    return 0;
}
