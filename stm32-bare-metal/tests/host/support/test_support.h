/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Shared helpers for the host tests: a "basic hardware" hook that makes the
 * register fake behave like a healthy part (ready flags follow their enable
 * bits, SWS follows SW, DMA EN clears at once, flash BSY clears), and knobs a
 * test can turn to break one behaviour.
 */
#ifndef BM_TEST_SUPPORT_H
#define BM_TEST_SUPPORT_H

#include <stdbool.h>
#include <stdint.h>

#include "regs_fake.h"

typedef struct {
    bool hse_dead;           /* HSERDY never sets */
    bool pll_dead;           /* PLLRDY never sets */
    bool dma_drop_mode;      /* CIRC and HTIE do not stick in DMA SxCR */
    uint32_t flash_sr_on_op; /* FLASH_SR bits to raise when an operation starts */
} bm_test_hw_t;

extern bm_test_hw_t g_test_hw;

/* Reset the fake and install the basic hardware hooks. */
void bm_test_reset(void);
/* The basic hooks, for tests that chain their own hook after them. */
void bm_test_basic_write_hook(uint32_t addr, uint32_t value);

#endif /* BM_TEST_SUPPORT_H */
