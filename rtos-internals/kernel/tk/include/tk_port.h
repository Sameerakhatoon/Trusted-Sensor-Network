/*
 * tk_port.h - the port contract (spec 6.11).
 *
 * The portable core calls only these functions. A port is the Cortex-M4F
 * port (kernel/port/cm4f), the RISC-V RV32IMAC port (kernel/port/rv32) or the
 * host simulation port (kernel/port/sim). Swapping the port is the only change
 * needed to move the kernel to another machine (TK-RV-01).
 */
#ifndef TK_PORT_H
#define TK_PORT_H

#include <stdbool.h>
#include <stdint.h>

#include "tk.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the initial frame of a task below `top` and return the saved SP. */
uint32_t *tk_port_stack_init(uint32_t *top, tk_entry_t entry, void *arg);

/* Start the first task (tk_current). Never returns. */
void tk_port_start_first(void) __attribute__((noreturn));

/* Request a deferred context switch from task context. On hardware ports the
 * switch happens when the outermost critical section ends. */
void tk_port_yield(void);
void tk_port_yield_from_isr(bool woken);

/* Task-level critical sections, with nesting (TK-ISR-01). */
void tk_port_crit_enter(void);
void tk_port_crit_exit(void);
/* ISR-level critical sections, no counter (TK-ISR-02). */
uint32_t tk_port_crit_enter_isr(void);
void tk_port_crit_exit_isr(uint32_t saved);

/* True when running in handler mode / a trap. */
bool tk_port_in_isr(void);
/* True when the running ISR may call _from_isr APIs (TK-ISR-05). */
bool tk_port_isr_prio_ok(void);

void tk_port_tick_init(uint32_t hz);
/* Sleep with the tick suppressed for up to `ticks` ticks; announces the
 * elapsed ticks itself through tk_tick_announce(). */
void tk_port_tickless_sleep(uint32_t ticks);
/* Plain idle wait for an interrupt. */
void tk_port_idle_wait(void);

/* Free-running 64-bit cycle counter (DWT CYCCNT extended, or mcycle). */
uint64_t tk_port_cycles(void);

/* Stack guard for the incoming task: MPU region on CM4F, no-op elsewhere. */
void tk_port_stack_guard(const tk_tcb_t *next);
/* Trace ID output: GPIO pins on the board, a marker elsewhere. */
void tk_port_trace_task(uint8_t id);

/* Console output used by tk_task_exit and tk_assert_fail diagnostics. */
void tk_port_putc(char c);
/* Stop after a fatal kernel error. */
void tk_port_fatal(void) __attribute__((noreturn));
/* Lowest and highest address of the handler stack, for TK-STK-07. */
void tk_port_msp_region(uint32_t **lo, uint32_t **hi);

/* ---- interface from the port into the core ---------------------------- */
/* Advance the kernel tick by n ticks; returns true if a switch is needed. */
bool tk_tick_announce(uint32_t n);
/* Pick the next task and make it tk_current. Called by the port's switch
 * routine with kernel interrupts masked. */
void tk_switch(void);
/* Ticks until the earliest timed wake, or TK_FOREVER. */
uint32_t tk_ticks_to_next_wake(void);
/* True when only the idle task is ready, so the tick may be suppressed. */
bool tk_tickless_ok(void);
/* Trap for a task function that returns (TK-CTX-06). */
void tk_task_exit(void);

/* The running task; the port's assembly reads tk_current->sp. */
extern tk_tcb_t *volatile tk_current;

#ifdef __cplusplus
}
#endif

#endif /* TK_PORT_H */
