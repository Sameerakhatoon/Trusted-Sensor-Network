/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Register fake for host tests. Each peripheral base address gets a RAM block;
 * every write through BM_WR is recorded in order with its real address, and
 * tests may install hooks that react to writes and reads like the hardware.
 */
#ifndef BM_REGS_FAKE_H
#define BM_REGS_FAKE_H

#include <setjmp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BM_FAKE_LOG_MAX 8192U

typedef struct {
    uint32_t addr;
    uint32_t value;
} bm_fake_write_t;

/* Called after a write is stored. May change other registers. */
typedef void (*bm_fake_write_hook_t)(uint32_t addr, uint32_t value);
/* Called before a read returns; may replace *value (and the stored value). */
typedef void (*bm_fake_read_hook_t)(uint32_t addr, uint32_t *value);

void bm_fake_reset(void);
void bm_fake_set_write_hook(bm_fake_write_hook_t hook);
void bm_fake_set_read_hook(bm_fake_read_hook_t hook);

/* Direct access to a fake register (no logging, no hooks). */
uint32_t *bm_fake_reg(uint32_t addr);
uint32_t bm_fake_get(uint32_t addr);
void bm_fake_put(uint32_t addr, uint32_t value);

/* Write log. */
size_t bm_fake_log_count(void);
const bm_fake_write_t *bm_fake_log(size_t idx);
void bm_fake_log_clear(void);
/* Index of the first write to addr at or after start (with value & mask ==
 * expected when mask is nonzero), or -1. */
long bm_fake_log_find(size_t start, uint32_t addr, uint32_t mask, uint32_t expected);
/* Number of writes to addr. */
size_t bm_fake_log_writes_to(uint32_t addr);
/* Number of reads of addr since the last reset. */
size_t bm_fake_reads_of(uint32_t addr);

/* CPU fake state (cpu_fake.c). */
extern uint32_t g_fake_basepri;
extern uint32_t g_fake_primask;
extern uint32_t g_fake_wfi_count;
extern uint32_t g_fake_bkpt_count;
extern uint32_t g_fake_dsb_count;
extern uint32_t g_fake_msp;
extern uint32_t g_fake_psp;
extern uint32_t g_fake_control;
/* Called on each bm_wfi(); lets a test advance simulated hardware. */
extern void (*g_fake_wfi_hook)(void);
/* When set, a requested system reset (AIRCR.SYSRESETREQ) longjmps here. */
extern jmp_buf *g_fake_reset_jmp;
/* Cycle counter step per CYCCNT read, so bounded waits expire quickly. */
extern uint32_t g_fake_cyccnt_step;
void bm_fake_cpu_reset(void);

#endif /* BM_REGS_FAKE_H */
