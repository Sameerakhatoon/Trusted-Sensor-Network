/* SPDX-License-Identifier: Apache-2.0 */
#include "regs_fake.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bm_reg.h"

#define MAX_BLOCKS 64U
#define POOL_BYTES (256U * 1024U)

typedef struct {
    uintptr_t base;
    uint32_t size;
    uint8_t *mem;
} block_t;

static block_t s_blocks[MAX_BLOCKS];
static size_t s_nblocks;
static _Alignas(8) uint8_t s_pool[POOL_BYTES];
static size_t s_pool_used;

static bm_fake_write_t s_log[BM_FAKE_LOG_MAX];
static size_t s_log_n;
static bm_fake_write_hook_t s_whook;
static bm_fake_read_hook_t s_rhook;

#define READ_TRACK 64U
static uint32_t s_read_addr[READ_TRACK];
static size_t s_read_cnt[READ_TRACK];
static size_t s_read_n;

static block_t *find_block_by_base(uintptr_t base)
{
    for (size_t i = 0; i < s_nblocks; i++) {
        if (s_blocks[i].base == base) {
            return &s_blocks[i];
        }
    }
    return NULL;
}

static block_t *find_block_by_addr(uintptr_t addr)
{
    for (size_t i = 0; i < s_nblocks; i++) {
        if ((addr >= s_blocks[i].base) && (addr < s_blocks[i].base + s_blocks[i].size)) {
            return &s_blocks[i];
        }
    }
    return NULL;
}

static block_t *block_for_ptr(const volatile void *p)
{
    const uint8_t *q = (const uint8_t *)(uintptr_t)p;
    for (size_t i = 0; i < s_nblocks; i++) {
        if ((q >= s_blocks[i].mem) && (q < s_blocks[i].mem + s_blocks[i].size)) {
            return &s_blocks[i];
        }
    }
    return NULL;
}

void *bm_fake_periph(uintptr_t base, uint32_t size)
{
    block_t *b = find_block_by_base(base);
    if (b != NULL) {
        if (b->size >= size) {
            return b->mem;
        }
        fprintf(stderr, "regs_fake: block 0x%08lx requested larger (%u > %u)\n", (unsigned long)base, size, b->size);
        abort();
    }
    /* A block created earlier by bm_fake_put() on a 1 KB boundary may already
     * cover this peripheral (for example a preset of SCB->ICSR at 0xE000ED04
     * makes a block at 0xE000EC00). Reuse it so that driver writes and
     * bm_fake_get() see the same storage. */
    b = find_block_by_addr(base);
    if ((b != NULL) && (base + size <= b->base + b->size)) {
        return b->mem + (base - b->base);
    }
    if (s_nblocks >= MAX_BLOCKS) {
        fprintf(stderr, "regs_fake: too many blocks\n");
        abort();
    }
    const uint32_t rounded = (size + 7U) & ~7U;
    if (s_pool_used + rounded > POOL_BYTES) {
        fprintf(stderr, "regs_fake: pool exhausted\n");
        abort();
    }
    b = &s_blocks[s_nblocks++];
    b->base = base;
    b->size = rounded;
    b->mem = &s_pool[s_pool_used];
    s_pool_used += rounded;
    return b->mem;
}

static uint32_t addr_of(const volatile uint32_t *reg)
{
    const block_t *b = block_for_ptr(reg);
    if (b == NULL) {
        /* Not a register: plain memory (for example a DMA buffer). */
        return (uint32_t)(uintptr_t)reg;
    }
    return (uint32_t)(b->base + (size_t)((const uint8_t *)(uintptr_t)reg - b->mem));
}

static void track_read(uint32_t addr)
{
    for (size_t i = 0; i < s_read_n; i++) {
        if (s_read_addr[i] == addr) {
            s_read_cnt[i]++;
            return;
        }
    }
    if (s_read_n < READ_TRACK) {
        s_read_addr[s_read_n] = addr;
        s_read_cnt[s_read_n] = 1U;
        s_read_n++;
    }
}

uint32_t bm_reg_read(const volatile uint32_t *reg)
{
    const uint32_t addr = addr_of(reg);
    uint32_t value = *reg;
    if (addr == 0xE0001004UL) { /* DWT_CYCCNT advances on every read */
        value += g_fake_cyccnt_step;
        *(volatile uint32_t *)(uintptr_t)reg = value;
    }
    track_read(addr);
    if (s_rhook != NULL) {
        s_rhook(addr, &value);
    }
    return value;
}

void bm_reg_write(volatile uint32_t *reg, uint32_t value)
{
    const uint32_t addr = addr_of(reg);
    *reg = value;
    if (s_log_n < BM_FAKE_LOG_MAX) {
        s_log[s_log_n].addr = addr;
        s_log[s_log_n].value = value;
        s_log_n++;
    }
    if (s_whook != NULL) {
        s_whook(addr, value);
    }
}

void bm_fake_reset(void)
{
    for (size_t i = 0; i < s_nblocks; i++) {
        memset(s_blocks[i].mem, 0, s_blocks[i].size);
    }
    s_log_n = 0U;
    s_whook = NULL;
    s_rhook = NULL;
    s_read_n = 0U;
    bm_fake_cpu_reset();
}

void bm_fake_set_write_hook(bm_fake_write_hook_t hook)
{
    s_whook = hook;
}

void bm_fake_set_read_hook(bm_fake_read_hook_t hook)
{
    s_rhook = hook;
}

uint32_t *bm_fake_reg(uint32_t addr)
{
    block_t *b = find_block_by_addr(addr);
    if (b == NULL) {
        /* Create a block on first use so tests can preset registers. */
        (void)bm_fake_periph(addr & ~0x3FFUL, 0x400U);
        b = find_block_by_addr(addr);
    }
    return (uint32_t *)(void *)(b->mem + (addr - b->base));
}

uint32_t bm_fake_get(uint32_t addr)
{
    return *bm_fake_reg(addr);
}

void bm_fake_put(uint32_t addr, uint32_t value)
{
    *bm_fake_reg(addr) = value;
}

size_t bm_fake_log_count(void)
{
    return s_log_n;
}

const bm_fake_write_t *bm_fake_log(size_t idx)
{
    return (idx < s_log_n) ? &s_log[idx] : NULL;
}

void bm_fake_log_clear(void)
{
    s_log_n = 0U;
}

long bm_fake_log_find(size_t start, uint32_t addr, uint32_t mask, uint32_t expected)
{
    for (size_t i = start; i < s_log_n; i++) {
        if ((s_log[i].addr == addr) && ((mask == 0U) || ((s_log[i].value & mask) == expected))) {
            return (long)i;
        }
    }
    return -1;
}

size_t bm_fake_log_writes_to(uint32_t addr)
{
    size_t n = 0U;
    for (size_t i = 0; i < s_log_n; i++) {
        if (s_log[i].addr == addr) {
            n++;
        }
    }
    return n;
}

size_t bm_fake_reads_of(uint32_t addr)
{
    for (size_t i = 0; i < s_read_n; i++) {
        if (s_read_addr[i] == addr) {
            return s_read_cnt[i];
        }
    }
    return 0U;
}
