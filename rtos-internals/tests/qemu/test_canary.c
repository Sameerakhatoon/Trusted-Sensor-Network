/*
 * test_canary.c - T-QEMU-08: a frame that jumps over the 32-byte MPU guard
 * and writes into the canary is caught at the next switch; a frame that
 * jumps over both the guard and the canary is not caught by anything. That
 * second case is the documented gap that PSPLIM closes on ARMv8-M, and that
 * -Wframe-larger-than= bounds in the product build (TK-STK-05).
 * @verifies TK-STK-02 TK-STK-06
 */
#include "board.h"
#include "tk.h"
#include "tk_board.h"
#include "ttest.h"

#define SW 256u

typedef struct {
    uint32_t below[16]; /* sacrificial memory under the stack for the gap case */
    uint32_t stack[SW] __attribute__((aligned(32)));
} padded_stack_t;

static padded_stack_t a_mem __attribute__((aligned(32)));
static padded_stack_t b_mem __attribute__((aligned(32)));
static uint32_t mon_stack[SW] __attribute__((aligned(32)));
static tk_tcb_t a_tcb, b_tcb, mon_tcb;
static volatile uint32_t b_done, nkill;
static volatile uint32_t kill_how;

void tk_overflow_hook(tk_tcb_t *t, uint32_t how)
{
    (void)t;
    nkill++;
    kill_how = how;
}

/* Allocate a frame whose lowest byte lands on `target` and write it there,
 * without touching anything between: one `sub sp` then one store. */
__attribute__((noinline)) static void big_frame_write(uint32_t target)
{
    uint32_t sp;
    __asm volatile("mov %0, sp" : "=r"(sp));
    uint32_t n = (sp - target + 7u) & ~7u;
    volatile uint8_t *p = (volatile uint8_t *)__builtin_alloca(n);
    p[0] = 0x55u;
    __asm volatile("" ::"r"(p) : "memory");
}

static void a_task(void *arg)
{
    (void)arg;
    /* lands in canary word 2: below the guard, inside the canary */
    big_frame_write((uint32_t)(uintptr_t)&a_mem.stack[2]);
    tk_yield(); /* the switch-out check runs here */
    for (;;) {
        tk_delay(100);
    }
}

static void b_task(void *arg)
{
    (void)arg;
    /* lands 32 bytes below the stack: past the guard and the canary */
    big_frame_write((uint32_t)(uintptr_t)&b_mem.below[8]);
    tk_yield();
    b_done = 1;
    for (;;) {
        tk_delay(100);
    }
}

static void monitor(void *arg)
{
    (void)arg;
    tk_delay(5);
    T_EQ(a_tcb.state, TK_DEAD);
    T_EQ(kill_how, TK_OVF_CANARY);
    T_EQ(nkill, 1);
    T_EQ(b_done, 1);
    T_CHECK(b_tcb.state != TK_DEAD);
    T_CHECK(tk_stack_canary_ok(&b_tcb));
    T_EQ(b_mem.below[8] & 0xFFu, 0x55u); /* the write happened, undetected */
    T_PRINT("gap: a frame larger than guard + canary escaped every check (missed, as documented)\n");
    ttest_end();
}

int main(void)
{
    board_init();
    T_BEGIN("T-QEMU-08 canary and the large-frame gap");
    tk_init();
    (void)tk_task_create(&a_tcb, "a", a_task, NULL, a_mem.stack, SW, 4);
    (void)tk_task_create(&b_tcb, "b", b_task, NULL, b_mem.stack, SW, 3);
    (void)tk_task_create(&mon_tcb, "monitor", monitor, NULL, mon_stack, SW, 2);
    tk_start();
    return 0;
}
