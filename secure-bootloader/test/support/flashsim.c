/* SPDX-License-Identifier: Apache-2.0 */
#include "flashsim.h"

#include <stdlib.h>
#include <string.h>

#include "tsn_layout.h"

#define OTP_TOTAL 528u /* 512 data + 16 lock bytes */

struct flashsim_snap {
    uint8_t flash[TSN_FLASH_SIZE];
    uint8_t otp[OTP_TOTAL];
};

static uint8_t g_flash[TSN_FLASH_SIZE];
static uint8_t g_otp[OTP_TOTAL];
static uint32_t g_ops;
static uint32_t g_cut_at;
static fs_cut_mode_t g_cut_mode;
static uint32_t g_rng;
static uint32_t g_torn_kind;
static bool g_dead;
static uint32_t g_erases[12];
static uint32_t g_overwrites;

static const uint32_t k_sector_base[12] = {0x08000000u, 0x08004000u, 0x08008000u, 0x0800C000u,
                                           0x08010000u, 0x08020000u, 0x08040000u, 0x08060000u,
                                           0x08080000u, 0x080A0000u, 0x080C0000u, 0x080E0000u};
static const uint32_t k_sector_size[12] = {0x4000u,  0x4000u,  0x4000u,  0x4000u,
                                           0x10000u, 0x20000u, 0x20000u, 0x20000u,
                                           0x20000u, 0x20000u, 0x20000u, 0x20000u};

static uint32_t rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

void flashsim_reset(void)
{
    (void)memset(g_flash, 0xFF, sizeof(g_flash));
    (void)memset(g_otp, 0xFF, sizeof(g_otp));
    (void)memset(g_erases, 0, sizeof(g_erases));
    g_ops = 0u;
    g_overwrites = 0u;
    g_dead = false;
    g_cut_mode = FS_CUT_NONE;
}

void flashsim_arm_cut(uint32_t op_index, fs_cut_mode_t mode, uint32_t seed)
{
    g_cut_at = op_index;
    g_cut_mode = mode;
    g_rng = (seed * 2654435761u) | 1u;
    g_torn_kind = seed & 1u;
}

void flashsim_disarm(void)
{
    g_cut_mode = FS_CUT_NONE;
}

void flashsim_power_on(void)
{
    g_dead = false;
    g_cut_mode = FS_CUT_NONE;
}

bool flashsim_dead(void)
{
    return g_dead;
}

uint32_t flashsim_ops(void)
{
    return g_ops;
}

void flashsim_clear_ops(void)
{
    g_ops = 0u;
}

uint32_t flashsim_overwrites(void)
{
    return g_overwrites;
}

static int sector_index(uint32_t base)
{
    for (int i = 0; i < 12; i++) {
        if (k_sector_base[i] == base) {
            return i;
        }
    }
    return -1;
}

uint32_t flashsim_erase_count(uint32_t sector_base)
{
    int i = sector_index(sector_base);
    return (i < 0) ? 0u : g_erases[i];
}

uint8_t *flashsim_ptr(uint32_t addr)
{
    if ((addr >= TSN_FLASH_BASE) && (addr < (TSN_FLASH_BASE + TSN_FLASH_SIZE))) {
        return &g_flash[addr - TSN_FLASH_BASE];
    }
    if ((addr >= TSN_OTP_BASE) && (addr < (TSN_OTP_BASE + OTP_TOTAL))) {
        return &g_otp[addr - TSN_OTP_BASE];
    }
    return NULL;
}

/* Decide what operation number g_ops does: 0 normal, 1 skip, 2 torn,
 * 3 complete then die. Advances the counter. */
static uint8_t g_tr_kind[FS_TRACE_MAX];
static uint32_t g_tr_addr[FS_TRACE_MAX];

void flashsim_trace_get(uint32_t i, uint8_t *kind, uint32_t *addr)
{
    *kind = (i < FS_TRACE_MAX) ? g_tr_kind[i] : 0u;
    *addr = (i < FS_TRACE_MAX) ? g_tr_addr[i] : 0u;
}

static int begin_op_traced(uint8_t kind, uint32_t addr)
{
    int what = 0;
    if (g_dead) {
        return -1;
    }
    if (g_ops < FS_TRACE_MAX) {
        g_tr_kind[g_ops] = kind;
        g_tr_addr[g_ops] = addr;
    }
    if ((g_cut_mode != FS_CUT_NONE) && (g_ops == g_cut_at)) {
        what = (g_cut_mode == FS_CUT_BEFORE) ? 1 : ((g_cut_mode == FS_CUT_TORN) ? 2 : 3);
    }
    g_ops++;
    return what;
}

int flashsim_erase(uint32_t sector_base)
{
    int i = sector_index(sector_base);
    int what;
    if (i < 0) {
        return -1;
    }
    what = begin_op_traced(FS_OP_ERASE, sector_base);
    if (what < 0) {
        return -1;
    }
    uint8_t *p = &g_flash[sector_base - TSN_FLASH_BASE];
    uint32_t n = k_sector_size[i];
    if (what == 1) {
        g_dead = true;
        return -1;
    }
    if (what == 2) {
        if (g_torn_kind == 0u) {
            for (uint32_t k = 0u; k < n; k++) {
                p[k] = (uint8_t)(p[k] | (uint8_t)rnd()); /* some bits erased */
            }
        } else {
            for (uint32_t k = 0u; k < n; k++) {
                p[k] = (uint8_t)rnd(); /* arbitrary pattern */
            }
        }
        g_dead = true;
        return -1;
    }
    (void)memset(p, 0xFF, n);
    g_erases[i]++;
    if (what == 3) {
        g_dead = true;
        return -1;
    }
    return 0;
}

static int program_bytes(uint8_t *p, const uint8_t *src, uint32_t n, uint8_t kind, uint32_t addr)
{
    int what = begin_op_traced(kind, addr);
    if (what < 0) {
        return -1;
    }
    if (what == 1) {
        g_dead = true;
        return -1;
    }
    for (uint32_t k = 0u; k < n; k++) {
        if ((uint8_t)(~p[k] & src[k]) != 0u) {
            g_overwrites++;
        }
        if (what == 2) {
            /* torn: each bit that should clear does so with probability 1/2 */
            uint8_t clear = (uint8_t)(p[k] & (uint8_t)~src[k]);
            p[k] = (uint8_t)(p[k] & (uint8_t)~(clear & (uint8_t)rnd()));
        } else {
            p[k] = (uint8_t)(p[k] & src[k]);
        }
    }
    if (what >= 2) {
        g_dead = true;
        return -1;
    }
    return 0;
}

int flashsim_program(uint32_t addr, const uint32_t *words, uint32_t n)
{
    uint8_t buf[4096];
    if (((addr & 3u) != 0u) || (n == 0u) || ((n * 4u) > sizeof(buf)) ||
        (addr < TSN_FLASH_BASE) || ((addr - TSN_FLASH_BASE) + (n * 4u) > TSN_FLASH_SIZE)) {
        return -1;
    }
    for (uint32_t i = 0u; i < n; i++) {
        buf[i * 4u] = (uint8_t)words[i];
        buf[i * 4u + 1u] = (uint8_t)(words[i] >> 8);
        buf[i * 4u + 2u] = (uint8_t)(words[i] >> 16);
        buf[i * 4u + 3u] = (uint8_t)(words[i] >> 24);
    }
    return program_bytes(&g_flash[addr - TSN_FLASH_BASE], buf, n * 4u, FS_OP_PROGRAM, addr);
}

static int if_erase(void *ctx, uint32_t addr)
{
    (void)ctx;
    return flashsim_erase(addr);
}

static int if_program(void *ctx, uint32_t addr, const uint32_t *words, size_t n)
{
    (void)ctx;
    return flashsim_program(addr, words, (uint32_t)n);
}

static int if_read(void *ctx, uint32_t addr, void *buf, size_t n)
{
    (void)ctx;
    uint8_t *p = flashsim_ptr(addr);
    if ((p == NULL) || (flashsim_ptr((uint32_t)(addr + n - 1u)) == NULL)) {
        return -1;
    }
    (void)memcpy(buf, p, n);
    return 0;
}

static int otp_program(void *ctx, uint32_t addr, uint8_t value)
{
    (void)ctx;
    uint8_t *p = flashsim_ptr(addr);
    if ((p == NULL) || (addr < TSN_OTP_BASE)) {
        return -1;
    }
    /* A locked block refuses programming (RM0090 s3.8: WRPERR). */
    if (addr < TSN_OTP_LOCK_BASE) {
        uint32_t block = (addr - TSN_OTP_BASE) / TSN_OTP_BLOCK_SIZE;
        if (g_otp[512u + block] != 0xFFu) {
            return -1;
        }
    }
    return program_bytes(p, &value, 1u, FS_OP_OTP, addr);
}

static const bs_flash_if_t k_if = {if_erase, if_program, if_read, NULL};
static const otp_if_t k_otp_if = {if_read, otp_program, NULL};

const bs_flash_if_t *flashsim_if(void)
{
    return &k_if;
}

const otp_if_t *flashsim_otp_if(void)
{
    return &k_otp_if;
}

flashsim_snap_t *flashsim_snap_new(void)
{
    return (flashsim_snap_t *)malloc(sizeof(flashsim_snap_t));
}

void flashsim_snap_save(flashsim_snap_t *s)
{
    (void)memcpy(s->flash, g_flash, sizeof(g_flash));
    (void)memcpy(s->otp, g_otp, sizeof(g_otp));
}

void flashsim_snap_load(const flashsim_snap_t *s)
{
    (void)memcpy(g_flash, s->flash, sizeof(g_flash));
    (void)memcpy(g_otp, s->otp, sizeof(g_otp));
}

void flashsim_snap_free(flashsim_snap_t *s)
{
    free(s);
}
