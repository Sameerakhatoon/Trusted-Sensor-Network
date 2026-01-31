/*
 * port_sim.c - host simulation port (spec 5.3).
 *
 * There is no real context switch on the host. The port keeps the same
 * deferred-switch rule as the hardware ports: a yield requested inside a
 * critical section or an ISR is remembered, and the switch decision is taken
 * when the outermost critical section or the ISR ends. Each decision is
 * recorded in sim_log so tests can assert the exact scheduling sequence.
 * A blocking call returns TK_PENDING; the test then checks the task's
 * wait_result after the event that releases it.
 */
#include "sim.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

sim_switch_t sim_log[SIM_LOG_MAX];
uint32_t sim_nlog;
char sim_out[SIM_OUT_MAX];
uint32_t sim_nout;
uint32_t sim_last_sleep;
uint8_t sim_last_trace;
const tk_tcb_t *sim_last_guard;
bool sim_echo;

static uint32_t nesting;
static bool pending;
static bool in_isr;
static bool isr_prio_ok = true;
static uint64_t cycles;
static jmp_buf start_jmp;
static uint32_t msp_area[64];

void sim_reset(void)
{
    sim_nlog = 0u;
    sim_nout = 0u;
    sim_out[0] = '\0';
    sim_last_sleep = 0u;
    nesting = 0u;
    pending = false;
    in_isr = false;
    isr_prio_ok = true;
    for (uint32_t i = 0; i < 64u; i++) {
        msp_area[i] = TK_STACK_PAINT;
    }
}

static void do_switch(void)
{
    const tk_tcb_t *from = tk_current;
    tk_switch();
    if (sim_nlog < SIM_LOG_MAX) {
        sim_log[sim_nlog].from = from;
        sim_log[sim_nlog].to = tk_current;
        sim_nlog++;
    }
}

uint32_t sim_crit_nesting(void) { return nesting; }

void sim_isr_enter(bool prio_ok)
{
    in_isr = true;
    isr_prio_ok = prio_ok;
}

void sim_isr_exit(void)
{
    in_isr = false;
    isr_prio_ok = true;
    if (pending && nesting == 0u) {
        pending = false;
        do_switch();
    }
}

void sim_tick(uint32_t n)
{
    sim_isr_enter(true);
    uint32_t saved = tk_port_crit_enter_isr();
    if (tk_tick_announce(n)) {
        tk_port_yield_from_isr(true);
    }
    tk_port_crit_exit_isr(saved);
    sim_isr_exit();
}

void sim_start(void)
{
    if (setjmp(start_jmp) == 0) {
        tk_start();
    }
}

/* ---- the port contract ---------------------------------------------------- */

uint32_t *tk_port_stack_init(uint32_t *top, tk_entry_t entry, void *arg)
{
    (void)entry;
    (void)arg;
    top = (uint32_t *)((uintptr_t)top & ~(uintptr_t)7u);
    return top - 17; /* the size of an integer-only Cortex-M frame */
}

void tk_port_start_first(void) { longjmp(start_jmp, 1); }

void tk_port_yield(void)
{
    if (nesting > 0u || in_isr) {
        pending = true;
    } else {
        do_switch();
    }
}

void tk_port_yield_from_isr(bool woken)
{
    if (woken) {
        pending = true;
    }
}

void tk_port_crit_enter(void) { nesting++; }

void tk_port_crit_exit(void)
{
    TK_ASSERT(nesting > 0u);
    nesting--;
    if (nesting == 0u && pending && !in_isr) {
        pending = false;
        do_switch();
    }
}

uint32_t tk_port_crit_enter_isr(void)
{
    uint32_t saved = nesting;
    nesting++;
    return saved;
}

void tk_port_crit_exit_isr(uint32_t saved) { nesting = saved; }

bool tk_port_in_isr(void) { return in_isr; }
bool tk_port_isr_prio_ok(void) { return isr_prio_ok; }

void tk_port_tick_init(uint32_t hz) { (void)hz; }

void tk_port_tickless_sleep(uint32_t ticks)
{
    sim_last_sleep = ticks;
    if (tk_tick_announce(ticks)) {
        tk_port_yield();
    }
}

void tk_port_idle_wait(void) {}

uint64_t tk_port_cycles(void)
{
    cycles += 10u;
    return cycles;
}

void tk_port_stack_guard(const tk_tcb_t *next) { sim_last_guard = next; }
void tk_port_trace_task(uint8_t id) { sim_last_trace = id; }

void tk_port_putc(char c)
{
    if (sim_nout + 1u < SIM_OUT_MAX) {
        sim_out[sim_nout++] = c;
        sim_out[sim_nout] = '\0';
    }
    if (sim_echo) {
        (void)putchar(c);
    }
}

void tk_port_fatal(void) { abort(); }

void tk_port_msp_region(uint32_t **lo, uint32_t **hi)
{
    *lo = &msp_area[0];
    *hi = &msp_area[64];
}
