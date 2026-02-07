/*
 * test_misuse.c - T-QEMU-06: kernel misuse turns into deterministic asserts:
 * a _from_isr call from an ISR above the kernel band (priority 2), a blocking
 * call and mutex calls from an ISR, and a PRIGROUP that leaves subpriority
 * bits among the implemented ones (FW-OS-02 / ADR-003 check in tk_start).
 * @verifies TK-ISR-05 TK-MTX-06
 */
#include "board.h"
#include "tk.h"
#include "tk_board.h"
#include "ttest.h"

#define REG32(a) (*(volatile uint32_t *)(a))
#define IRQ_HIGH 6 /* 0x20: above the kernel band */
#define IRQ_OK 7   /* 0x60: kernel-aware */

static tk_tcb_t t_tcb;
static uint32_t t_stack[512] __attribute__((aligned(32)));
static tk_sem_t s;
static tk_mutex_t m;
static volatile uint32_t seen_high, seen_ok;

static void high_isr(void)
{
    uint32_t before = ttest_asserts_seen;
    ttest_expect_assert = 1;
    (void)tk_sem_give_from_isr(&s, NULL);
    seen_high = ttest_asserts_seen - before;
    ttest_expect_assert = 0;
}

static void ok_isr(void)
{
    uint32_t before = ttest_asserts_seen;
    bool woken = false;
    (void)tk_sem_give_from_isr(&s, &woken); /* allowed: no assert */
    ttest_expect_assert = 3;
    (void)tk_sem_take(&s, 1);     /* blocking API from an ISR */
    (void)tk_mutex_lock(&m, 0);   /* mutexes are task-only */
    (void)tk_mutex_unlock(&m);
    seen_ok = ttest_asserts_seen - before;
    ttest_expect_assert = 0;
}

static void task(void *arg)
{
    (void)arg;
    T_EQ(ttest_asserts_seen, 1); /* the PRIGROUP check in tk_start */
    board_irq_set_handler(IRQ_HIGH, high_isr);
    board_irq_set_handler(IRQ_OK, ok_isr);
    board_irq_setup(IRQ_HIGH, 0x20);
    board_irq_setup(IRQ_OK, 0x60);
    board_irq_pend(IRQ_HIGH);
    __asm volatile("dsb\n isb");
    T_EQ(seen_high, 1);
    board_irq_pend(IRQ_OK);
    __asm volatile("dsb\n isb");
    T_EQ(seen_ok, 3);
    ttest_end();
}

int main(void)
{
    board_init();
    T_BEGIN("T-QEMU-06 isr misuse asserts");
    tk_init();
    tk_sem_init(&s, 0, 4);
    tk_mutex_init(&m, true);
    (void)tk_task_create(&t_tcb, "t", task, NULL, t_stack, 512, 5);
    /* PRIGROUP = 1 puts bit 1 into the subpriority field; with 8 implemented
     * bits (QEMU) or 4 (F407: allowed up to 3) the check differs, so the test
     * uses a value that is wrong for an 8-bit core: QEMU implements 8. */
    REG32(0xE000ED0Cu) = (0x05FAu << 16) | (1u << 8);
    ttest_expect_assert = 1;
    tk_start();
    return 0;
}
