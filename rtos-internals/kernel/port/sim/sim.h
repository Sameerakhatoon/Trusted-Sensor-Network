/*
 * sim.h - helpers that host tests use to drive the simulation port.
 */
#ifndef TK_SIM_H
#define TK_SIM_H

#include <stdbool.h>
#include <stdint.h>

#include "tk.h"
#include "tk_port.h"

#define SIM_LOG_MAX 256u
#define SIM_OUT_MAX 4096u

typedef struct {
    const tk_tcb_t *from;
    const tk_tcb_t *to;
} sim_switch_t;

extern sim_switch_t sim_log[SIM_LOG_MAX];
extern uint32_t sim_nlog;
extern char sim_out[SIM_OUT_MAX];
extern uint32_t sim_nout;
extern uint32_t sim_last_sleep;
extern uint8_t sim_last_trace;
extern const tk_tcb_t *sim_last_guard;
extern bool sim_echo;

void sim_reset(void);
void sim_start(void);                /* tk_start() and return to the test */
void sim_tick(uint32_t n);           /* one tick interrupt announcing n ticks */
void sim_isr_enter(bool prio_ok);    /* pretend to be inside an ISR */
void sim_isr_exit(void);             /* ISR exit: take a pending switch */
uint32_t sim_crit_nesting(void);

#endif /* TK_SIM_H */
