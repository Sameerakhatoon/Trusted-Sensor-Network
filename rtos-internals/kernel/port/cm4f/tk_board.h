/*
 * tk_board.h - what the Cortex-M4F port needs from the board. Every hook has
 * a weak default in port.c; a board overrides the ones it supports.
 */
#ifndef TK_BOARD_H
#define TK_BOARD_H

#include <stdbool.h>
#include <stdint.h>

uint32_t tk_board_core_hz(void);          /* SysTick clock (CLKSOURCE = core) */
void tk_board_trace_task(uint8_t id);     /* task ID on the trace pins (TK-MEAS-03) */
void tk_board_trace_tick(void);           /* tick pin pulse (TA-TRC-03) */
void tk_board_trace_sleep(bool asleep);   /* tick pin low while asleep */
void tk_board_putc(char c);               /* console */
void tk_board_fatal(void);                /* stop: test exit or breakpoint */
bool tk_board_has_dwt(void);              /* false where CYCCNT is not modelled */

/* Where switch.S and tk_port_cycles() read the cycle counter. */
extern volatile uint32_t *volatile tk_cyc_src;

/* Exposed for tests and the stats dump. */
uint8_t tk_port_exception_prio(uint32_t exc);
uint32_t tk_port_crit_nesting(void);
extern volatile uint32_t tk_port_last_mmfsr;
extern volatile uint32_t tk_port_tl_wake_icsr;

#endif
