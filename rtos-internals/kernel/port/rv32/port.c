/*
 * port.c - the tk port for RV32IMAC in machine mode on QEMU virt
 * (spec 6.11, TK-RV-01 to TK-RV-07).
 *
 * Sources: RISC-V Privileged Architecture (mstatus, mie, mip, mcause,
 * mtvec, mcycle; the RV32 mtimecmp update sequence in the machine timer
 * section); the SiFive CLINT layout used by QEMU's ACLINT (MSIP at +0x0,
 * mtimecmp at +0x4000, mtime at +0xBFF8 from 0x02000000; checked against
 * include/hw/intc/riscv_aclint.h, 10 MHz timebase).
 *
 * Mapping from the Cortex-M port:
 *   PendSV          -> machine software interrupt (MSIP), mcause 3
 *   SysTick         -> machine timer interrupt, mcause 7
 *   BASEPRI band    -> none: mstatus.MIE masks everything (TK-RV-05)
 *   MPU guard       -> none (PMP does not bind M-mode unless locked)
 */
#include <stdint.h>

#include "tk_internal.h"
#include "tk_port.h"
#include "tk_rv_board.h"

#define CLINT 0x02000000u
#define MSIP0 (*(volatile uint32_t *)(CLINT + 0x0u))
#define MTIMECMP_LO (*(volatile uint32_t *)(CLINT + 0x4000u))
#define MTIMECMP_HI (*(volatile uint32_t *)(CLINT + 0x4004u))
#define MTIME_LO (*(volatile uint32_t *)(CLINT + 0xBFF8u))
#define MTIME_HI (*(volatile uint32_t *)(CLINT + 0xBFFCu))

#define MSTATUS_MIE (1u << 3)
#define MSTATUS_MPIE (1u << 7)
#define MSTATUS_MPP_M (3u << 11)
#define MIE_MSIE (1u << 3)
#define MIE_MTIE (1u << 7)
#define MIP_MSIP (1u << 3)
#define MCAUSE_INT (1u << 31)

#define CSR_READ(csr)                                                                              \
    ({                                                                                             \
        uint32_t v_;                                                                               \
        __asm volatile("csrr %0, " #csr : "=r"(v_));                                               \
        v_;                                                                                        \
    })

extern void tk_rv_trap(void);
extern void tk_rv_restore(void) __attribute__((noreturn));
extern uint32_t __global_pointer$[];
extern uint32_t __isr_stack_bottom[], __isr_stack_top[];

volatile uint32_t tk_rv_cause_count[4]; /* timer, software, ecall, other */
static volatile bool in_trap;
static uint32_t crit_nesting;
static uint64_t tick_interval;
static uint64_t last_cmp;

__attribute__((weak)) uint32_t tk_board_timebase_hz(void) { return 10000000u; }
__attribute__((weak)) void tk_board_tick_hook(void) {}
__attribute__((weak)) void tk_board_trace_task(uint8_t id) { (void)id; }
__attribute__((weak)) void tk_board_putc(char c) { (void)c; }
__attribute__((weak)) void tk_board_fatal(void)
{
    for (;;) {
    }
}

uint64_t tk_rv_mtime(void)
{
    uint32_t hi, lo;
    do {
        hi = MTIME_HI;
        lo = MTIME_LO;
    } while (hi != MTIME_HI);
    return ((uint64_t)hi << 32) | lo;
}

/* TK-RV-07: never let the 64-bit compare pass through a value below the
 * target while half written (privileged spec, machine timer registers). */
void tk_rv_set_mtimecmp(uint64_t v)
{
    MTIMECMP_HI = 0xFFFFFFFFu;
    MTIMECMP_LO = (uint32_t)v;
    MTIMECMP_HI = (uint32_t)(v >> 32);
}

/* ---- frames ------------------------------------------------------------ */

uint32_t *tk_port_stack_init(uint32_t *top, tk_entry_t entry, void *arg)
{
    uint32_t *sp = (uint32_t *)((uintptr_t)top & ~(uintptr_t)15u) - 32;
    for (uint32_t i = 3; i < 32u; i++) {
        sp[i] = 0x01010101u * i; /* x3..x31: recognisable values */
    }
    sp[0] = (uint32_t)(uintptr_t)entry;                     /* mepc */
    sp[1] = (uint32_t)(uintptr_t)tk_task_exit;              /* ra */
    sp[2] = MSTATUS_MPP_M | MSTATUS_MPIE;                   /* mstatus */
    sp[3] = (uint32_t)(uintptr_t)__global_pointer$;         /* gp */
    sp[4] = 0u;                                             /* tp */
    sp[10] = (uint32_t)(uintptr_t)arg;                      /* a0 */
    return sp;
}

/* ---- critical sections: mstatus.MIE with nesting (TK-RV-05) ----------- */

void tk_port_crit_enter(void)
{
    __asm volatile("csrc mstatus, %0" ::"r"(MSTATUS_MIE) : "memory");
    crit_nesting++;
}

void tk_port_crit_exit(void)
{
    TK_ASSERT(crit_nesting > 0u);
    if (--crit_nesting == 0u && !in_trap) {
        __asm volatile("csrs mstatus, %0" ::"r"(MSTATUS_MIE) : "memory");
    }
}

uint32_t tk_port_crit_enter_isr(void)
{
    uint32_t old;
    __asm volatile("csrrc %0, mstatus, %1" : "=r"(old) : "r"(MSTATUS_MIE) : "memory");
    return old & MSTATUS_MIE;
}

void tk_port_crit_exit_isr(uint32_t saved)
{
    if (saved != 0u) {
        __asm volatile("csrs mstatus, %0" ::"r"(MSTATUS_MIE) : "memory");
    }
}

/* ---- yield: MSIP plays PendSV (TK-RV-04) ------------------------------- */

void tk_port_yield(void) { MSIP0 = 1u; }

void tk_port_yield_from_isr(bool woken)
{
    if (woken) {
        MSIP0 = 1u;
    }
}

bool tk_port_in_isr(void) { return in_trap; }
bool tk_port_isr_prio_ok(void) { return true; } /* one level: no band to check */

/* ---- timer (TK-RV-03) --------------------------------------------------- */

void tk_port_tick_init(uint32_t hz)
{
    tick_interval = tk_board_timebase_hz() / hz;
    last_cmp = tk_rv_mtime();
    tk_rv_set_mtimecmp(last_cmp + tick_interval);
}

static void timer_trap(void)
{
    tk_rv_cause_count[0]++;
    tk_sched.k.tick_irqs++;
    /* Relative to the previous compare, not to mtime: no drift. A late
     * handler may find the next compare already passed; the timer then
     * fires again at once, which is correct. */
    last_cmp += tick_interval;
    tk_rv_set_mtimecmp(last_cmp + tick_interval);
    tk_board_tick_hook();
    if (tk_tick_announce(1u)) {
        MSIP0 = 1u;
    }
}

void tk_port_idle_wait(void) { __asm volatile("wfi"); }

void tk_port_tickless_sleep(uint32_t ticks)
{
    __asm volatile("csrc mstatus, %0" ::"r"(MSTATUS_MIE) : "memory");
    uint32_t n = tk_ticks_to_next_wake();
    if (ticks < n) {
        n = ticks;
    }
    if (!tk_tickless_ok() || n < TK_TICKLESS_MIN_TICKS) {
        __asm volatile("csrs mstatus, %0" ::"r"(MSTATUS_MIE) : "memory");
        return;
    }
    /* last_cmp is the boundary of the tick now running; the regular compare
     * is last_cmp + interval. Move it out to the n-th boundary. */
    tk_rv_set_mtimecmp(last_cmp + (uint64_t)n * tick_interval);
    __asm volatile("wfi"); /* wakes on a pending enabled interrupt even with MIE clear */
    uint64_t now = tk_rv_mtime();
    uint32_t done = (uint32_t)((now - last_cmp) / tick_interval);
    if (done > n) {
        done = n;
    }
    last_cmp += (uint64_t)done * tick_interval;
    tk_rv_set_mtimecmp(last_cmp + tick_interval);
    tk_sched.k.tickless_sleeps++;
    tk_sched.k.ticks_suppressed += done;
    if (tk_tick_announce(done)) {
        MSIP0 = 1u;
    }
    __asm volatile("csrs mstatus, %0" ::"r"(MSTATUS_MIE) : "memory");
}

uint64_t tk_port_cycles(void)
{
    uint32_t hi, lo;
    do {
        hi = CSR_READ(mcycleh);
        lo = CSR_READ(mcycle);
    } while (hi != CSR_READ(mcycleh));
    return ((uint64_t)hi << 32) | lo;
}

/* ---- the trap ------------------------------------------------------------ */

void tk_rv_trap_c(uint32_t mcause, uint32_t mepc, uint32_t mtval)
{
    in_trap = true;
    if ((mcause & MCAUSE_INT) != 0u) {
        uint32_t code = mcause & 0x1Fu;
        if (code == 7u) {
            timer_trap();
        } else if (code == 3u) {
            tk_rv_cause_count[1]++;
        } else {
            tk_rv_cause_count[3]++;
        }
    } else if (mcause == 11u) {
        /* ecall from M-mode: a synchronous yield. Resume after the ecall. */
        tk_rv_cause_count[2]++;
        tk_current->sp[0] = mepc + 4u;
        tk_tcb_t *c = tk_current; /* MIE is already clear inside the trap */
        if (c->state == TK_RUNNING) {
            tk_ready_remove(c);
            tk_ready_insert(c, false);
        }
        MSIP0 = 1u;
    } else {
        tk_print(tk_port_putc, "tk: trap mcause=%x mepc=%08x mtval=%08x task=%s\n", mcause, mepc,
                 mtval, tk_current->name);
        tk_port_fatal();
    }
    /* Take the deferred switch before leaving (the PendSV tail). */
    if ((CSR_READ(mip) & MIP_MSIP) != 0u || MSIP0 != 0u) {
        MSIP0 = 0u;
        tk_switch();
    }
    in_trap = false;
}

void tk_port_start_first(void)
{
    __asm volatile("csrw mtvec, %0" ::"r"((uint32_t)(uintptr_t)tk_rv_trap)); /* direct mode */
    __asm volatile("csrs mie, %0" ::"r"(MIE_MSIE | MIE_MTIE));
    for (uint32_t *p = __isr_stack_bottom; (uintptr_t)p + 64u < (uintptr_t)__isr_stack_top; p++) {
        *p = TK_STACK_PAINT;
    }
    tk_rv_restore();
}

void tk_port_stack_guard(const tk_tcb_t *next) { (void)next; }
void tk_port_trace_task(uint8_t id) { tk_board_trace_task(id); }
void tk_port_putc(char c) { tk_board_putc(c); }

void tk_port_fatal(void)
{
    __asm volatile("csrc mstatus, %0" ::"r"(MSTATUS_MIE));
    tk_board_fatal();
    for (;;) {
    }
}

void tk_port_msp_region(uint32_t **lo, uint32_t **hi)
{
    *lo = __isr_stack_bottom;
    *hi = __isr_stack_top;
}
