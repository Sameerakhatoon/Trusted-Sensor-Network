/*
 * port.c - the tk port for the Cortex-M4F (spec 6.1, 6.3, 6.4, 6.9, 6.10).
 *
 * Sources: ARMv7-M Architecture Reference Manual DDI 0403E (B1.5 exception
 * model, B3.2 system control block, B3.3 SysTick, B3.5 PMSAv7 MPU, C1.8
 * DWT), Cortex-M4 Devices Generic User Guide DUI 0553 (4.6 FPU registers),
 * Arm AN298 (lazy stacking). Board specifics (core clock, trace pins,
 * console, cycle counter address) come through the weak tk_board_* hooks.
 */
#include <stdint.h>

#include "tk_board.h"
#include "tk_internal.h"
#include "tk_port.h"
#include "tk_tickless_math.h"

#define REG32(a) (*(volatile uint32_t *)(a))
#define REG8(a)  (*(volatile uint8_t *)(a))

#define SCB_ICSR         REG32(0xE000ED04u)
#define SCB_VTOR         REG32(0xE000ED08u)
#define SCB_AIRCR        REG32(0xE000ED0Cu)
#define SCB_SHPR_BYTE(n) REG8(0xE000ED18u + (n)) /* n = exception number - 4 */
#define SCB_SHPR3        REG32(0xE000ED20u)
#define SCB_SHCSR        REG32(0xE000ED24u)
#define SCB_CFSR         REG32(0xE000ED28u)
#define SCB_MMFAR        REG32(0xE000ED34u)
#define SCB_CPACR        REG32(0xE000ED88u)
#define FPU_FPCCR        REG32(0xE000EF34u)
#define NVIC_IPR_BYTE(n) REG8(0xE000E400u + (n))
#define SYST_CSR         REG32(0xE000E010u)
#define SYST_RVR         REG32(0xE000E014u)
#define SYST_CVR         REG32(0xE000E018u)
#define DEMCR            REG32(0xE000EDFCu)
#define DWT_CTRL         REG32(0xE0001000u)
#define DWT_CYCCNT_ADDR  0xE0001004u
#define MPU_TYPE         REG32(0xE000ED90u)
#define MPU_CTRL         REG32(0xE000ED94u)
#define MPU_RNR          REG32(0xE000ED98u)
#define MPU_RBAR         REG32(0xE000ED9Cu)
#define MPU_RASR         REG32(0xE000EDA0u)

#define ICSR_PENDSVSET    (1u << 28)
#define ICSR_PENDSTSET    (1u << 26)
#define ICSR_PENDSTCLR    (1u << 25)
#define SYST_ENABLE       (1u << 0)
#define SYST_TICKINT      (1u << 1)
#define SYST_CLKSOURCE    (1u << 2)
#define SYST_COUNTFLAG    (1u << 16)
#define FPCCR_ASPEN       (1u << 31)
#define FPCCR_LSPEN       (1u << 30)
#define FPCCR_LSPACT      (1u << 0)
#define SHCSR_MEMFAULTENA (1u << 16)
#define CFSR_MSTKERR      (1u << 4)
#define CFSR_MMARVALID    (1u << 7)

/* Read by switch.S: where the cycle counter lives. The board may point it at
 * another free-running counter; the default is the DWT. */
static volatile uint32_t no_counter;
volatile uint32_t *volatile tk_cyc_src = &no_counter;

volatile uint32_t tk_port_tl_wake_icsr;
static uint32_t crit_nesting;
static uint32_t tick_cycles; /* SysTick cycles per tick */
static uint32_t cyc_hi, cyc_last;
static uint8_t prio_mask = 0xF0u;

/* ---- board hooks (weak defaults) --------------------------------------- */

__attribute__((weak)) uint32_t tk_board_core_hz(void) { return 16000000u; }
__attribute__((weak)) void tk_board_trace_task(uint8_t id) { (void)id; }
__attribute__((weak)) void tk_board_trace_tick(void) {}
__attribute__((weak)) void tk_board_trace_sleep(bool asleep) { (void)asleep; }
__attribute__((weak)) void tk_board_putc(char c) { (void)c; }
__attribute__((weak)) void tk_board_fatal(void)
{
    for (;;) {
        __asm volatile("bkpt #0");
    }
}
__attribute__((weak)) bool tk_board_has_dwt(void) { return true; }

/* ---- small inline assembly helpers ----------------------------------------- */

static inline uint32_t get_ipsr(void)
{
    uint32_t v;
    __asm volatile("mrs %0, ipsr" : "=r"(v));
    return v & 0x1FFu;
}

static inline void set_basepri(uint32_t v)
{
    __asm volatile("msr basepri, %0\n dsb\n isb" ::"r"(v) : "memory");
}

static inline uint32_t get_basepri(void)
{
    uint32_t v;
    __asm volatile("mrs %0, basepri" : "=r"(v));
    return v;
}

/* ---- task frames ------------------------------------------------------------ */

/* TK-CTX-06: 8-byte aligned, xPSR Thumb bit, PC with bit 0 clear, LR at the
 * task-exit trap, R0 = argument, software EXC_RETURN 0xFFFFFFFD (Thread mode,
 * PSP, basic frame). Registers get recognisable values for the debugger. */
uint32_t *tk_port_stack_init(uint32_t *top, tk_entry_t entry, void *arg)
{
    uint32_t *sp = (uint32_t *)((uintptr_t)top & ~(uintptr_t)7u);
    *--sp = 0x01000000u;                       /* xPSR: T bit */
    *--sp = (uint32_t)(uintptr_t)entry & ~1u;  /* PC */
    *--sp = (uint32_t)(uintptr_t)tk_task_exit; /* LR */
    *--sp = 0x12121212u;                       /* R12 */
    *--sp = 0x03030303u;                       /* R3 */
    *--sp = 0x02020202u;                       /* R2 */
    *--sp = 0x01010101u;                       /* R1 */
    *--sp = (uint32_t)(uintptr_t)arg;          /* R0 */
    *--sp = 0xFFFFFFFDu;                       /* EXC_RETURN */
    for (uint32_t r = 11u; r >= 4u; r--) {
        *--sp = r * 0x01010101u; /* R11 .. R4 */
    }
    return sp;
}

/* ---- critical sections (TK-ISR-01 .. 03) --------------------------------- */

void tk_port_crit_enter(void)
{
    set_basepri(TK_BASEPRI_MAX);
    crit_nesting++;
}

void tk_port_crit_exit(void)
{
    TK_ASSERT(crit_nesting > 0u);
    if (--crit_nesting == 0u) {
        set_basepri(0u);
    }
}

uint32_t tk_port_crit_enter_isr(void)
{
    uint32_t old = get_basepri();
    set_basepri(TK_BASEPRI_MAX);
    return old;
}

void tk_port_crit_exit_isr(uint32_t saved) { set_basepri(saved); }

uint32_t tk_port_crit_nesting(void) { return crit_nesting; }

/* ---- yield ----------------------------------------------------------------- */

void tk_port_yield(void)
{
    SCB_ICSR = ICSR_PENDSVSET;
    __asm volatile("dsb\n isb" ::: "memory");
}

void tk_port_yield_from_isr(bool woken)
{
    if (woken) {
        SCB_ICSR = ICSR_PENDSVSET; /* runs when the outermost ISR returns */
    }
}

bool tk_port_in_isr(void) { return get_ipsr() != 0u; }

/* TK-ISR-05: the active exception's priority must be in the kernel band. */
uint8_t tk_port_exception_prio(uint32_t exc)
{
    if (exc >= 16u) {
        return NVIC_IPR_BYTE(exc - 16u);
    }
    if (exc >= 4u) {
        return SCB_SHPR_BYTE(exc - 4u);
    }
    return 0u; /* reset, NMI, HardFault: fixed negative priorities */
}

bool tk_port_isr_prio_ok(void)
{
    uint32_t exc = get_ipsr();
    if (exc == 0u) {
        return true;
    }
    if (exc < 4u) {
        return false;
    }
    return (uint8_t)(tk_port_exception_prio(exc) & prio_mask) >= TK_BASEPRI_MAX;
}

/* ---- cycles (TK-MEAS-01) ----------------------------------------------------- */

uint64_t tk_port_cycles(void)
{
    uint32_t saved = tk_port_crit_enter_isr();
    uint32_t now = *tk_cyc_src;
    if (now < cyc_last) {
        cyc_hi++;
    }
    cyc_last = now;
    uint64_t v = ((uint64_t)cyc_hi << 32) | now;
    tk_port_crit_exit_isr(saved);
    return v;
}

/* ---- tick ------------------------------------------------------------------ */

void tk_port_tick_init(uint32_t hz)
{
    /* Called by tk_start with tk_current already set: keep every interrupt
     * off until tk_port_start_asm has set the priorities and the PSP. */
    __asm volatile("cpsid i" ::: "memory");
    tick_cycles = tk_board_core_hz() / hz;
    TK_ASSERT(tick_cycles > 1u && tick_cycles - 1u <= TK_TL_MAX_RELOAD);
    SYST_CSR = 0u;
    SYST_RVR = tick_cycles - 1u;
    SYST_CVR = 0u;
    SYST_CSR = SYST_CLKSOURCE | SYST_TICKINT | SYST_ENABLE;
}

void SysTick_Handler(void)
{
    tk_board_trace_tick();
    uint32_t saved = tk_port_crit_enter_isr();
    tk_sched.k.tick_irqs++;
    (void)tk_port_cycles(); /* keeps the 64-bit extension current (wrap < 1 tick) */
    if (tk_tick_announce(1u)) {
        SCB_ICSR = ICSR_PENDSVSET;
    }
    tk_port_crit_exit_isr(saved);
}

void tk_port_idle_wait(void) { __asm volatile("dsb\n wfi\n isb"); }

/*
 * Tickless sleep (TK-TIM-04, TK-TIM-07). PRIMASK, not BASEPRI, is set around
 * the WFI: a WFI wakes only for an interrupt whose priority would preempt the
 * current execution priority, and BASEPRI counts in that test while PRIMASK
 * does not (ARMv7-M ARM B1.5.19, "WFI"). With BASEPRI raised a masked tick
 * could never wake the core.
 */
void tk_port_tickless_sleep(uint32_t ticks)
{
    __asm volatile("cpsid i\n dsb\n isb" ::: "memory");
    uint32_t n = tk_ticks_to_next_wake();
    if (ticks < n) {
        n = ticks;
    }
    if (!tk_tickless_ok() || n < TK_TICKLESS_MIN_TICKS || (SCB_ICSR & ICSR_PENDSTSET) != 0u) {
        __asm volatile("cpsie i\n isb" ::: "memory");
        return; /* a task became ready or a tick is due: do not sleep */
    }
    /* Reading CSR clears COUNTFLAG (ARMv7-M B3.3.3), so read it exactly once
     * and stop the counter with a plain write. The first version stopped it
     * with SYST_CSR &= ~ENABLE and tested COUNTFLAG afterwards; the flag was
     * always gone, every expiry looked like an early wake, and on QEMU the
     * tick ran 25 times slow because SysTick was stopped most of the time. */
    uint32_t csr = SYST_CSR;
    SYST_CSR = csr & ~(SYST_ENABLE | SYST_COUNTFLAG);
    uint32_t cur = SYST_CVR;
    if (cur == 0u || (csr & SYST_COUNTFLAG) != 0u || (SCB_ICSR & ICSR_PENDSTSET) != 0u) {
        SYST_CSR = csr | SYST_ENABLE; /* at a boundary: let the tick run normally */
        __asm volatile("cpsie i\n isb" ::: "memory");
        return;
    }
    tk_tl_plan_t p = tk_tl_plan(n, cur, tick_cycles);
    SYST_RVR = p.reload - 1u;
    SYST_CVR = 0u;
    SYST_CSR |= SYST_ENABLE;

    tk_board_trace_sleep(true);
    __asm volatile("dsb\n wfi\n isb" ::: "memory");
    tk_board_trace_sleep(false);
    tk_port_tl_wake_icsr = SCB_ICSR; /* which exception ended the sleep */

    csr = SYST_CSR;
    SYST_CSR = csr & ~(SYST_ENABLE | SYST_COUNTFLAG);
    tk_tl_wake_t w;
    if ((csr & SYST_COUNTFLAG) != 0u || (SCB_ICSR & ICSR_PENDSTSET) != 0u) {
        w.ticks = p.ticks; /* the reload expired: the planned wake */
        w.to_next = tick_cycles;
        SCB_ICSR = ICSR_PENDSTCLR; /* accounted here, not by the ISR */
    } else {
        w = tk_tl_elapsed(p.reload, SYST_CVR, cur, tick_cycles);
    }
    if (w.to_next < 32u) {
        w.ticks++;
        w.to_next += tick_cycles;
    }
    SYST_RVR = w.to_next - 1u;
    SYST_CVR = 0u;
    SYST_CSR |= SYST_ENABLE;
    SYST_RVR = tick_cycles - 1u; /* applies from the next reload */

    tk_sched.k.tickless_sleeps++;
    tk_sched.k.ticks_suppressed += w.ticks;
    if (tk_tick_announce(w.ticks)) {
        SCB_ICSR = ICSR_PENDSVSET;
    }
    __asm volatile("cpsie i\n isb" ::: "memory");
}

/* ---- stack guard (TK-STK-03) ------------------------------------------------- */

void tk_port_stack_guard(const tk_tcb_t *next)
{
#if TK_STACK_GUARD
    /* Region 7: 32 bytes, no access, execute never, just above the canary.
     * RASR: XN (28), AP = 000 (24..26), SIZE = 4 (2^(4+1) = 32), ENABLE. */
    uint32_t base = (uint32_t)(uintptr_t)(next->stack_base + TK_CANARY_WORDS);
    MPU_RNR = 7u;
    MPU_RBAR = base & ~31u;
    MPU_RASR = (1u << 28) | (4u << 1) | 1u;
#else
    (void)next;
#endif
}

/* Last MemManage status seen, for tests and the fault report. */
volatile uint32_t tk_port_last_mmfsr;

/* C part of MemManage_Handler for a fault in Thread mode. */
void tk_port_memfault_task(uint32_t exc_return)
{
    (void)exc_return;
    uint32_t cfsr = SCB_CFSR;
    tk_port_last_mmfsr = cfsr & 0xFFu;
    uint32_t addr = (cfsr & CFSR_MMARVALID) != 0u ? SCB_MMFAR : 0u;
    SCB_CFSR = cfsr & 0xFFu; /* clear MMFSR (write one to clear) */
    /* Discard a lazy FP save reserved in the dead task's frame; it may point
     * into the guard region and would fault again on the next FP use. */
    FPU_FPCCR &= ~FPCCR_LSPACT;
    /* The dead task may have died inside a critical section; its nesting
     * count dies with it (the restore path clears BASEPRI). */
    crit_nesting = 0u;
    tk_tcb_t *t = tk_current;
    tk_print(tk_port_putc, "tk: memmanage in %s cfsr=%08x addr=%08x%s\n", t->name, cfsr, addr,
             (cfsr & CFSR_MSTKERR) != 0u ? " (stacking)" : "");
    tk_stack_overflow(t, TK_OVF_GUARD);
}

void tk_port_memfault_handler(uint32_t exc_return)
{
    tk_print(tk_port_putc, "tk: memmanage in handler mode, exc_return=%08x cfsr=%08x\n", exc_return,
             SCB_CFSR);
    tk_port_fatal();
}

/* ---- start ---------------------------------------------------------------- */

extern void tk_port_start_asm(void) __attribute__((noreturn));

/* TK-STK-07: paint the handler stack below the current SP. */
static void paint_msp(void)
{
    uint32_t *lo, *hi, sp;
    tk_port_msp_region(&lo, &hi);
    __asm volatile("mov %0, sp" : "=r"(sp));
    for (uint32_t *p = lo; p < hi && (uint32_t)(uintptr_t)p < sp - 64u; p++) {
        *p = TK_STACK_PAINT;
    }
}

void tk_port_start_first(void)
{
    __asm volatile("cpsid i");
    /* How many priority bits are implemented? Write all ones, read back. */
    uint8_t saved = NVIC_IPR_BYTE(0);
    NVIC_IPR_BYTE(0) = 0xFFu;
    prio_mask = NVIC_IPR_BYTE(0);
    NVIC_IPR_BYTE(0) = saved;
    uint32_t bits = 0u;
    for (uint32_t m = prio_mask; (m & 0x80u) != 0u; m <<= 1) {
        bits++;
    }
    /* All implemented bits must be preemption bits (ADR-003): PRIGROUP may
     * only cover unimplemented low bits. */
    uint32_t prigroup = (SCB_AIRCR >> 8) & 7u;
    uint32_t max_prigroup = bits >= 8u ? 0u : 7u - bits;
    TK_ASSERT(prigroup <= max_prigroup);

    /* PendSV and SysTick lowest (TK-CTX-02), SVCall highest configurable. */
    SCB_SHPR3 = (SCB_SHPR3 & 0x0000FFFFu) | ((uint32_t)TK_PRIO_LOWEST_HW << 16) |
                ((uint32_t)TK_PRIO_LOWEST_HW << 24);
    SCB_SHPR_BYTE(11u - 4u) = 0x00u;
    TK_ASSERT((SCB_SHPR3 >> 16) ==
              (((uint32_t)(TK_PRIO_LOWEST_HW & prio_mask) << 8) | (TK_PRIO_LOWEST_HW & prio_mask)));

    /* TK-CTX-05: FPU full access, lazy preservation on. */
    SCB_CPACR |= (0xFu << 20);
    FPU_FPCCR |= FPCCR_ASPEN | FPCCR_LSPEN;

    if (tk_board_has_dwt()) {
        DEMCR |= (1u << 24); /* TRCENA */
        DWT_CTRL |= 1u;      /* CYCCNTENA */
        tk_cyc_src = (volatile uint32_t *)DWT_CYCCNT_ADDR;
    }

#if TK_STACK_GUARD
    if ((MPU_TYPE >> 8 & 0xFFu) >= 8u) {
        tk_port_stack_guard(tk_current);
        SCB_SHCSR |= SHCSR_MEMFAULTENA;
        MPU_CTRL = (1u << 2) | 1u; /* PRIVDEFENA | ENABLE */
        __asm volatile("dsb\n isb");
    }
#endif
    paint_msp();
    tk_port_start_asm();
}

void tk_port_trace_task(uint8_t id) { tk_board_trace_task(id); }
void tk_port_putc(char c) { tk_board_putc(c); }

void tk_port_fatal(void)
{
    __asm volatile("cpsid i");
    tk_board_fatal();
    for (;;) {
    }
}

extern uint32_t __msp_limit[];
extern uint32_t __msp_top[];

void tk_port_msp_region(uint32_t **lo, uint32_t **hi)
{
    *lo = __msp_limit;
    *hi = __msp_top;
}
