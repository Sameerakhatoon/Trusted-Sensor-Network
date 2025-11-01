/* SPDX-License-Identifier: Apache-2.0 */
/* Pure crash record construction and decoding, host tested. */
#include "bm_crash.h"

#include <string.h>

#include "bm_core_regs.h"
#include "bm_crc32.h"

static bool in_range(uintptr_t a, uintptr_t len, uintptr_t lo, uintptr_t hi)
{
    return (a >= lo) && (a <= hi) && (len <= (hi - a));
}

void bm_crash_build(bm_crash_record_v1 *r, const uint32_t *frame, uintptr_t frame_addr, uint32_t exc_return,
                    uint32_t reason_flags, const bm_crash_ctx_t *ctx)
{
    (void)memset(r, 0, sizeof *r);
    r->magic = BM_CRASH_MAGIC;
    r->version = BM_CRASH_VERSION;
    r->size = (uint32_t)sizeof *r;
    r->reason = (uint16_t)(reason_flags & 0xFFU);
    r->exc_return = exc_return;
    r->msp = ctx->msp;
    r->psp = ctx->psp;
    r->control = ctx->control;
    r->cfsr = ctx->cfsr;
    r->hfsr = ctx->hfsr;
    r->afsr = ctx->afsr;
    r->shcsr = ctx->shcsr;
    r->icsr = ctx->icsr;
    r->uptime_ms = ctx->uptime_ms;
    r->boot_count = ctx->boot_count;
    /* MMFAR and BFAR only when their valid bits say so (BM-FLT-04). */
    r->mmfar = ((ctx->cfsr & BM_CFSR_MMARVALID) != 0U) ? ctx->mmfar : 0U;
    r->bfar = ((ctx->cfsr & BM_CFSR_BFARVALID) != 0U) ? ctx->bfar : 0U;
    if (ctx->build_id != NULL) {
        (void)memcpy(r->build_id, ctx->build_id, sizeof r->build_id);
    }

    /* EXC_RETURN bit 4 = 0: the hardware stacked an extended frame with FPU
     * state (ARMv7-M ARM, exception entry). The integer registers sit at the
     * same offsets in both frames. */
    const bool extended = (exc_return & 0x10U) == 0U;
    const uintptr_t frame_len = extended ? 104U : 32U;
    if (extended) {
        r->flags |= BM_CRASH_FLAG_FPU_FRAME;
    }

    bool valid = (frame != NULL) && ((reason_flags & BM_FAULT_ENTRY_FRAME_INVALID) == 0U);
    /* A frame inside the stack guard was never written (the stacking itself
     * faulted) and cannot be read from MemManage with the MPU on. */
    if (valid && (frame_addr >= ctx->guard_start) && (frame_addr < ctx->guard_end)) {
        r->flags |= BM_CRASH_FLAG_GUARD_HIT;
        valid = false;
    }
    if (valid && ((ctx->cfsr & (BM_CFSR_MSTKERR | BM_CFSR_STKERR)) != 0U)) {
        valid = false; /* stacking failed: the frame contents are not trustworthy */
    }
    if (valid && !in_range(frame_addr, frame_len, ctx->ccm_start, ctx->ccm_end) &&
        !in_range(frame_addr, frame_len, ctx->sram_start, ctx->sram_end)) {
        valid = false;
    }
    if (!valid) {
        r->flags |= BM_CRASH_FLAG_FRAME_INVALID;
        (void)memcpy(r->context, "?", 2U);
        return;
    }
    r->r0 = frame[0];
    r->r1 = frame[1];
    r->r2 = frame[2];
    r->r3 = frame[3];
    r->r12 = frame[4];
    r->lr = frame[5];
    r->pc = frame[6];
    r->xpsr = frame[7];

    /* Context: the exception number the code was in when it faulted. */
    const uint32_t ipsr = r->xpsr & 0x1FFU;
    if (ipsr == 0U) {
        (void)memcpy(r->context, "main", 5U);
    } else {
        const char *pre = (ipsr >= BM_EXC_IRQ0) ? "irq " : "exc ";
        const uint32_t n = (ipsr >= BM_EXC_IRQ0) ? (ipsr - BM_EXC_IRQ0) : ipsr;
        (void)memcpy(r->context, pre, 4U);
        r->context[4] = (char)('0' + (char)((n / 100U) % 10U));
        r->context[5] = (char)('0' + (char)((n / 10U) % 10U));
        r->context[6] = (char)('0' + (char)(n % 10U));
    }

    /* Stack snapshot from the frame pointer, clipped to its RAM block. */
    const uintptr_t end = (frame_addr >= ctx->sram_start) ? ctx->sram_end : ctx->ccm_end;
    uintptr_t avail = (end - frame_addr) / 4U;
    if (avail > BM_CRASH_STACK_WORDS) {
        avail = BM_CRASH_STACK_WORDS;
    }
    r->stack_base = (uint32_t)frame_addr;
    r->stack_len = (uint16_t)(avail * 4U);
    for (uintptr_t i = 0U; i < avail; i++) {
        r->stack[i] = frame[i];
    }
}

uint32_t bm_crash_crc(const bm_crash_record_v1 *r)
{
    const uint8_t *p = (const uint8_t *)r;
    const size_t start = offsetof(bm_crash_record_v1, boot_count);
    return bm_crc32(0U, &p[start], sizeof *r - start);
}

void bm_crash_seal(bm_crash_record_v1 *r)
{
    r->crc32 = bm_crash_crc(r);
}

bool bm_crash_valid(const bm_crash_record_v1 *r)
{
    return (r->magic == BM_CRASH_MAGIC) && (r->version == BM_CRASH_VERSION) && (r->size == sizeof *r) &&
           (r->crc32 == bm_crash_crc(r));
}

typedef struct {
    uint32_t bit;
    const char *name;
} bit_name_t;

static const bit_name_t s_cfsr_names[] = {
    {BM_CFSR_IACCVIOL, "IACCVIOL"},
    {BM_CFSR_DACCVIOL, "DACCVIOL"},
    {BM_CFSR_MUNSTKERR, "MUNSTKERR"},
    {BM_CFSR_MSTKERR, "MSTKERR"},
    {BM_CFSR_MLSPERR, "MLSPERR"},
    {BM_CFSR_MMARVALID, "MMARVALID"},
    {BM_CFSR_IBUSERR, "IBUSERR"},
    {BM_CFSR_PRECISERR, "PRECISERR"},
    {BM_CFSR_IMPRECISERR, "IMPRECISERR"},
    {BM_CFSR_UNSTKERR, "UNSTKERR"},
    {BM_CFSR_STKERR, "STKERR"},
    {BM_CFSR_LSPERR, "LSPERR"},
    {BM_CFSR_BFARVALID, "BFARVALID"},
    {BM_CFSR_UNDEFINSTR, "UNDEFINSTR"},
    {BM_CFSR_INVSTATE, "INVSTATE"},
    {BM_CFSR_INVPC, "INVPC"},
    {BM_CFSR_NOCP, "NOCP"},
    {BM_CFSR_UNALIGNED, "UNALIGNED"},
    {BM_CFSR_DIVBYZERO, "DIVBYZERO"},
};

static const bit_name_t s_hfsr_names[] = {
    {BM_HFSR_VECTTBL, "VECTTBL"},
    {BM_HFSR_FORCED, "FORCED"},
    {BM_HFSR_DEBUGEVT, "DEBUGEVT"},
};

static uint32_t decode(uint32_t v, const bit_name_t *t, size_t n, char *buf, size_t cap)
{
    size_t o = 0U;
    uint32_t count = 0U;
    if ((buf != NULL) && (cap > 0U)) {
        buf[0] = '\0';
    }
    for (size_t i = 0U; i < n; i++) {
        if ((v & t[i].bit) == 0U) {
            continue;
        }
        count++;
        const size_t len = strlen(t[i].name);
        if ((buf != NULL) && ((o + len + 2U) <= cap)) {
            if (o > 0U) {
                buf[o++] = ' ';
            }
            (void)memcpy(&buf[o], t[i].name, len);
            o += len;
            buf[o] = '\0';
        }
    }
    return count;
}

uint32_t bm_crash_decode_cfsr(uint32_t cfsr, char *buf, size_t cap)
{
    return decode(cfsr, s_cfsr_names, sizeof s_cfsr_names / sizeof s_cfsr_names[0], buf, cap);
}

uint32_t bm_crash_decode_hfsr(uint32_t hfsr, char *buf, size_t cap)
{
    return decode(hfsr, s_hfsr_names, sizeof s_hfsr_names / sizeof s_hfsr_names[0], buf, cap);
}

const char *bm_crash_reason_name(uint16_t reason)
{
    static const char *const names[] = {"NONE", "HARDFAULT",     "MEMMANAGE", "BUSFAULT", "USAGEFAULT",
                                        "NMI",  "UNHANDLED_IRQ", "ASSERT",    "WDG_EARLY"};
    return (reason < (sizeof names / sizeof names[0])) ? names[reason] : "UNKNOWN";
}
