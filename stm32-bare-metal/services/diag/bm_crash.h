/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Crash record, version 1 (section 6.25). Shared with repos 2, 3 and 4:
 * repo 3 exposes it as UDS DID 0xFD23 and repo 4 decodes it with
 * tools/crashdecode.py. Packed, little-endian, CRC-32/ISO-HDLC over every
 * byte after the crc32 field. Do not change the layout without bumping
 * the version.
 */
#ifndef BM_CRASH_H
#define BM_CRASH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_CRASH_MAGIC       0x48535243UL /* "CRSH" little-endian */
#define BM_CRASH_VERSION     1U
#define BM_CRASH_STACK_WORDS 64U

typedef enum {
    BM_CRASH_NONE = 0,
    BM_CRASH_HARDFAULT = 1,
    BM_CRASH_MEMMANAGE = 2,
    BM_CRASH_BUSFAULT = 3,
    BM_CRASH_USAGEFAULT = 4,
    BM_CRASH_NMI = 5,
    BM_CRASH_UNHANDLED_IRQ = 6,
    BM_CRASH_ASSERT = 7,
    BM_CRASH_WDG_EARLY = 8,
} bm_crash_reason_t;

#define BM_CRASH_FLAG_FPU_FRAME     0x0001U
#define BM_CRASH_FLAG_FRAME_INVALID 0x0002U
#define BM_CRASH_FLAG_CONSUMED      0x0004U
#define BM_CRASH_FLAG_GUARD_HIT     0x0008U
#define BM_CRASH_FLAG_DEBUGGER      0x0010U

/* Flag passed by fault_entry.S in bits 8 and up of the reason argument. */
#define BM_FAULT_ENTRY_FRAME_INVALID 0x100U

typedef struct __attribute__((packed)) {
    uint32_t magic, version, size, crc32; /* crc over the rest */
    uint32_t boot_count, uptime_ms;
    uint16_t reason;
    uint16_t flags;
    uint8_t build_id[20];
    uint32_t exc_return, msp, psp, control;
    uint32_t r0, r1, r2, r3, r12, lr, pc, xpsr;
    uint32_t cfsr, hfsr, mmfar, bfar, afsr, shcsr, icsr;
    uint32_t assert_pc, assert_lr, assert_line;
    char context[16];
    uint32_t stack_base;
    uint16_t stack_len;
    uint16_t reserved;
    uint32_t stack[BM_CRASH_STACK_WORDS];
} bm_crash_record_v1;

_Static_assert(sizeof(bm_crash_record_v1) == 416U, "crash record v1 layout");
_Static_assert(sizeof(bm_crash_record_v1) <= 1024U, "fits the backup SRAM crash area");
_Static_assert(offsetof(bm_crash_record_v1, boot_count) == 16U, "crc covers everything from boot_count");
_Static_assert(offsetof(bm_crash_record_v1, pc) == 88U, "pc offset used by crashdecode.py");
_Static_assert(offsetof(bm_crash_record_v1, stack) == 160U, "stack offset used by crashdecode.py");

/* Core state captured alongside the stacked frame. */
typedef struct {
    uint32_t msp, psp, control;
    uint32_t cfsr, hfsr, mmfar, bfar, afsr, shcsr, icsr;
    uint32_t uptime_ms, boot_count;
    const uint8_t *build_id; /* 20 bytes, or NULL */
    /* Valid RAM for the stack snapshot and the guard bounds. */
    uintptr_t ccm_start, ccm_end, sram_start, sram_end;
    uintptr_t guard_start, guard_end;
} bm_crash_ctx_t;

/* Pure: build a record from a stacked frame (UT-FLT-01, UT-FLT-02).
 * frame may be NULL (assert, or invalid frame); reason_flags is the value
 * fault_entry.S passes (reason in the low byte, FRAME_INVALID in bit 8).
 * When the frame is accessed through the host, frame_addr gives its
 * target address for range checks; on the target it equals frame. */
void bm_crash_build(bm_crash_record_v1 *r, const uint32_t *frame, uintptr_t frame_addr, uint32_t exc_return,
                    uint32_t reason_flags, const bm_crash_ctx_t *ctx);
uint32_t bm_crash_crc(const bm_crash_record_v1 *r);
void bm_crash_seal(bm_crash_record_v1 *r);
bool bm_crash_valid(const bm_crash_record_v1 *r);

/* Pure decoders (UT-FLT-03): names of the set CFSR and HFSR bits, written
 * into buf separated by spaces. Return the number of names. */
uint32_t bm_crash_decode_cfsr(uint32_t cfsr, char *buf, size_t cap);
uint32_t bm_crash_decode_hfsr(uint32_t hfsr, char *buf, size_t cap);
const char *bm_crash_reason_name(uint16_t reason);

#endif /* BM_CRASH_H */
