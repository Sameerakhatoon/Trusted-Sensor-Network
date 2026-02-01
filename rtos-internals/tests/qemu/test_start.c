/*
 * test_start.c - T-QEMU-03: SVC start. The first task runs in Thread mode on
 * the PSP with its argument in r0, the MSP has been reset to the vector-table
 * value, PendSV and SysTick sit at the lowest priority, and a task function
 * that returns lands in tk_task_exit and is marked dead.
 * @verifies TK-CTX-01 TK-CTX-02 TK-CTX-03 TK-CTX-06
 */
#include "board.h"
#include "tk.h"
#include "tk_board.h"
#include "tk_port.h"
#include "ttest.h"

#define REG32(a) (*(volatile uint32_t *)(a))

static tk_tcb_t first_tcb, quitter_tcb;
static uint32_t first_stack[256] __attribute__((aligned(32)));
static uint32_t quitter_stack[256] __attribute__((aligned(32)));
static volatile uint32_t quitter_ran;

static void quitter(void *arg)
{
    (void)arg;
    quitter_ran = 1; /* and return: the LR in the frame is tk_task_exit */
}

static void first(void *arg)
{
    uint32_t control, msp, psp, ipsr, xpsr;
    __asm volatile("mrs %0, control" : "=r"(control));
    __asm volatile("mrs %0, msp" : "=r"(msp));
    __asm volatile("mrs %0, psp" : "=r"(psp));
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    __asm volatile("mrs %0, xpsr" : "=r"(xpsr));
    uint32_t initial_msp = *(volatile uint32_t *)REG32(0xE000ED08u);

    T_EQ((uint32_t)(uintptr_t)arg, 0xC0FFEE00u);       /* R0 = argument */
    T_EQ(ipsr, 0);                                     /* Thread mode */
    T_EQ(control & 2u, 2u);                            /* SPSEL: PSP */
    /* reset to the initial value, then the SVC frame (8 words) was pushed on
     * the MSP and abandoned when the SVC returned to the PSP */
    T_EQ(msp, initial_msp - 32u);
    T_CHECK(psp > (uint32_t)(uintptr_t)first_stack && psp < (uint32_t)(uintptr_t)(first_stack + 256));
    (void)xpsr; /* MRS reads the EPSR bits (T included) as zero: B5.2.3 */
    T_EQ(REG32(0xE000ED20u) >> 16, 0xF0F0u);           /* SysTick, PendSV priorities */
    T_EQ(tk_port_exception_prio(14), 0xF0u);
    T_EQ(tk_port_exception_prio(15), 0xF0u);
    T_EQ((REG32(0xE000EF34u) >> 30), 3u);              /* FPCCR ASPEN, LSPEN */
    T_EQ((REG32(0xE000ED88u) >> 20) & 0xFu, 0xFu);     /* CPACR CP10, CP11 */
    T_EQ((REG32(0xE000ED94u) & 5u), 5u);               /* MPU on, PRIVDEFENA */

    tk_delay(5); /* the quitter runs, returns and dies */
    T_EQ(quitter_ran, 1);
    T_EQ(quitter_tcb.state, TK_DEAD);
    T_CHECK(tk_now() >= 5u);
    T_CHECK(tk_msp_hwm() > 512u);
    T_PRINT("msp free words %u\n", tk_msp_hwm());
    ttest_end();
}

int main(void)
{
    board_init();
    T_BEGIN("T-QEMU-03 svc start");
    tk_init();
    (void)tk_task_create(&first_tcb, "first", first, (void *)0xC0FFEE00u, first_stack, 256, 5);
    (void)tk_task_create(&quitter_tcb, "quitter", quitter, NULL, quitter_stack, 256, 2);
    tk_start();
    return 0;
}
