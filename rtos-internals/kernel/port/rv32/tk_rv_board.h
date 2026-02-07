/*
 * tk_rv_board.h - what the RV32 port needs from the board, and the port's
 * own extras that tests use. Every hook has a weak default in port.c.
 */
#ifndef TK_RV_BOARD_H
#define TK_RV_BOARD_H

#include <stdint.h>

uint32_t tk_board_timebase_hz(void);  /* CLINT mtime rate (10 MHz on QEMU virt) */
void tk_board_tick_hook(void);        /* called from the timer trap */
void tk_board_trace_task(uint8_t id);
void tk_board_putc(char c);
void tk_board_fatal(void);

uint64_t tk_rv_mtime(void);
void tk_rv_set_mtimecmp(uint64_t v);
/* Traps seen, by cause: [0] timer, [1] software (MSIP), [2] ecall, [3] other. */
extern volatile uint32_t tk_rv_cause_count[4];

#endif
