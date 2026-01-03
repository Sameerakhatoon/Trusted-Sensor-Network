/* SPDX-License-Identifier: Apache-2.0 */
/* Bench hooks for test/hil; see hil_hooks.h. Built only with TSN_HIL_HOOKS=1. */
#include "hil_hooks.h"

#include <string.h>

#include "hal.h"
#include "links.h"
#include "sha256.h"
#include "tsn_layout.h"

#define BKP_HIL     2u
#define TRIG_MPU0   0x4D505530u /* "MPU0" */
#define TRIG_MPU1   0x4D505531u /* "MPU1" */
#define TRIG_VLOW   0x564C4F57u /* "VLOW" */
#define TRIG_OTP1   0x4F545031u /* "OTP1" */
#define PAINT       0xA5A5A5A5u
#define GUARD       32u /* the MPU stack guard, no access (mpu_cfg.c) */
#define OTP_BLOCK15 (TSN_OTP_BASE + (15u * TSN_OTP_BLOCK_SIZE))

extern uint32_t __stack_limit;
extern uint32_t g_hal_hclk;
extern uint32_t __stack_top;

static uint32_t g_trigger;

/* ---- tiny text output: no printf in the bootloader ---- */

static char *put_s(char *p, const char *s)
{
    while (*s != '\0') {
        *p++ = *s++;
    }
    return p;
}

static char *put_u(char *p, uint32_t v)
{
    char tmp[10];
    unsigned n = 0u;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    while (n > 0u) {
        *p++ = tmp[--n];
    }
    return p;
}

static char *put_kv(char *p, const char *k, uint32_t v)
{
    p = put_s(p, " ");
    p = put_s(p, k);
    p = put_s(p, "=");
    return put_u(p, v);
}

/* ---- MPU faults on purpose ---- */

static void exec_from_sram(void)
{
    static uint16_t code[2] = {0x4770u, 0x4770u}; /* bx lr: never runs, SRAM is XN */
    void (*fn)(void) = (void (*)(void))(((uintptr_t)code) | 1u);
    fn();
}

static uint32_t recurse(uint32_t depth)
{
    volatile uint8_t frame[256];
    frame[0] = (uint8_t)depth;
    if (depth > 0x10000u) { /* 16 MB of frames: far past the 8 KB stack and its guard */
        return frame[0];
    }
    return recurse(depth + 1u) + frame[0]; /* runs into the 32-byte guard first */
}

void hil_early(void)
{
    /* Paint the unused stack below the current frame (HIL-04 high-water mark). */
    uint32_t sp;
    __asm volatile("mov %0, sp" : "=r"(sp));
    /* Start above the MPU's 32-byte no-access guard at the stack bottom
     * (mpu_cfg.c region 6): painting the guard itself faulted the first
     * fw-hil build before it printed a byte. */
    for (uintptr_t a = (uintptr_t)&__stack_limit + GUARD; a < (sp - 64u); a += 4u) {
        *(uint32_t *)a = PAINT;
    }
    g_trigger = hal_bkp_read(BKP_HIL);
    if (g_trigger != 0u) {
        hal_bkp_write(BKP_HIL, 0u); /* exactly once */
    }
    if (g_trigger == TRIG_MPU0) {
        exec_from_sram();
    } else if (g_trigger == TRIG_MPU1) {
        (void)recurse(0u);
    } else {
        /* no fault requested */
    }
}

bool hil_vdd_low(void)
{
    return g_trigger == TRIG_VLOW;
}

/* Flash timing (HIL-05) is measured on the logic analyser from TP_FLASHOP
 * during a UDS erase and download, not here: a timing report in this build
 * stopped fitting S0 and S1 when repo 1 v0.9.3 grew the shared startup. */
void hil_bench(void)
{
    char line[96];
    char *p = line;
    if (g_trigger == TRIG_OTP1) {
        const otp_if_t *o = hal_otp_if();
        const uint8_t *blk = hal_map(OTP_BLOCK15);
        uint32_t before = 0u;
        while ((before < TSN_OTP_BLOCK_SIZE) && (blk[before] == 0x00u)) {
            before++;
        }
        if (before < TSN_OTP_BLOCK_SIZE) {
            (void)o->program_byte(o->ctx, OTP_BLOCK15 + before, 0x00u);
        }
        uint32_t after = 0u;
        while ((after < TSN_OTP_BLOCK_SIZE) && (blk[after] == 0x00u)) {
            after++;
        }
        p = put_s(p, "OTP15");
        p = put_kv(p, "before", before);
        p = put_kv(p, "after", after);
        *p = '\0';
        links_log(line);
    } else {
        /* nothing requested */
    }
}

void hil_report(uint32_t verify_cycles)
{
    char line[96];
    char *p = line;
    uint8_t d[32];
    uint32_t t0 = hal_cycles();
    sha256(hal_map(TSN_BL_BASE), 1024u, d);
    uint32_t sha_kb = hal_cycles() - t0;
    /* Addresses compared as integers: the two linker symbols are different
     * objects to C, and comparing their pointers is undefined (cppcheck). */
    const uintptr_t lo = (uintptr_t)&__stack_limit + GUARD;
    const uintptr_t hi = (uintptr_t)&__stack_top;
    uint32_t free_words = 0u;
    for (uintptr_t a = lo; (a < hi) && (*(const uint32_t *)a == PAINT); a += 4u) {
        free_words++;
    }
    uint32_t used = (uint32_t)(hi - lo) - (free_words * 4u);
    p = put_s(p, "PERF");
    p = put_kv(p, "sha_kb", sha_kb);
    p = put_kv(p, "verify", verify_cycles);
    p = put_kv(p, "boot", hal_cycles());
    p = put_kv(p, "stack", used);
    *p = '\0';
    links_log(line);
    while (!links_tx_idle()) {
    }
}
