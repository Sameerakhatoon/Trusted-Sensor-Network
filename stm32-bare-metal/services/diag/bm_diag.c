/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_diag.h"

#include <string.h>

#include "bm_assert.h"
#include "bm_bkp_map.h"
#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_flash.h"
#include "bm_regs.h"
#include "bm_sys.h"
#include "bm_time.h"
#include "bm_uart.h"
#include "bm_wdg.h"

typedef struct {
    uint8_t b[BM_BKPSRAM_SIZE];
} bm_bkpsram_t;
#define BKPSRAM ((bm_bkpsram_t *)BM_PERIPH(bm_bkpsram_t, BM_BKPSRAM_BASE_ADDR))

#if defined(BM_HOST) && BM_HOST
static const uint8_t s_host_build_id[20];
#define BUILD_ID_PTR (s_host_build_id)
#define GUARD_START  0x1000DE00UL
#define GUARD_END    0x1000DF00UL
#else
extern const uint8_t __build_id_note[]; /* array: the note is read past its first word */
extern uint32_t __stack_guard;
extern uint32_t __stack_limit;
/* The note is namesz, descsz, type, "GNU\0", then the 20-byte SHA-1. */
#define BUILD_ID_PTR (&__build_id_note[16])
#define GUARD_START  ((uintptr_t) & __stack_guard)
#define GUARD_END    ((uintptr_t) & __stack_limit)
#endif

static bm_diag_boot_t s_boot;

const uint8_t *bm_diag_build_id(void)
{
    return BUILD_ID_PTR;
}

bm_crash_record_v1 *bm_diag_bkp_record(void)
{
    return (bm_crash_record_v1 *)(void *)&BKPSRAM->b[BM_BKPSRAM_CRASH_OFF];
}

bm_reset_cause_t bm_reset_resolve(uint32_t csr, bool standby_flag)
{
    if ((csr & BM_RCC_CSR_PORRSTF) != 0U) {
        return BM_RESET_POR;
    }
    if (standby_flag) {
        return BM_RESET_STANDBY_WAKE;
    }
    if ((csr & BM_RCC_CSR_BORRSTF) != 0U) {
        return BM_RESET_BOR;
    }
    if ((csr & BM_RCC_CSR_IWDGRSTF) != 0U) {
        return BM_RESET_IWDG;
    }
    if ((csr & BM_RCC_CSR_WWDGRSTF) != 0U) {
        return BM_RESET_WWDG;
    }
    if ((csr & BM_RCC_CSR_LPWRRSTF) != 0U) {
        return BM_RESET_LOWPOWER;
    }
    if ((csr & BM_RCC_CSR_SFTRSTF) != 0U) {
        return BM_RESET_SOFTWARE;
    }
    if ((csr & BM_RCC_CSR_PINRSTF) != 0U) {
        return BM_RESET_PIN;
    }
    return BM_RESET_UNKNOWN;
}

const char *bm_reset_cause_name(bm_reset_cause_t c)
{
    static const char *const names[] = {"UNKNOWN",  "POR",      "BOR", "IWDG",        "WWDG",
                                        "LOWPOWER", "SOFTWARE", "PIN", "STANDBY_WAKE"};
    return ((uint32_t)c < (sizeof names / sizeof names[0])) ? names[c] : "UNKNOWN";
}

static void fill_ctx(bm_crash_ctx_t *c)
{
    (void)memset(c, 0, sizeof *c);
    c->msp = bm_get_msp();
    c->psp = bm_get_psp();
    c->control = bm_get_control();
    c->cfsr = BM_RD(BM_SCB->CFSR);
    c->hfsr = BM_RD(BM_SCB->HFSR);
    c->mmfar = BM_RD(BM_SCB->MMFAR);
    c->bfar = BM_RD(BM_SCB->BFAR);
    c->afsr = BM_RD(BM_SCB->AFSR);
    c->shcsr = BM_RD(BM_SCB->SHCSR);
    c->icsr = BM_RD(BM_SCB->ICSR);
    c->uptime_ms = bm_time_ms();
    c->boot_count = bm_bkp_read(BM_BKP_REG_BOOT_COUNT);
    c->build_id = BUILD_ID_PTR;
    c->ccm_start = BM_CCM_BASE_ADDR;
    c->ccm_end = BM_CCM_BASE_ADDR + BM_CCM_SIZE;
    c->sram_start = BM_SRAM1_BASE_ADDR;
    c->sram_end = BM_SRAM2_BASE_ADDR + BM_SRAM2_SIZE;
    c->guard_start = GUARD_START;
    c->guard_end = GUARD_END;
}

static void hex32(char *out, uint32_t v)
{
    static const char digits[] = "0123456789abcdef";
    for (int i = 7; i >= 0; i--) {
        out[i] = digits[v & 0xFU];
        v >>= 4;
    }
}

static void panic_summary(const bm_crash_record_v1 *r)
{
    /* "\r\nCRASH <reason> pc=xxxxxxxx lr=xxxxxxxx cfsr=xxxxxxxx ctx=...\r\n" */
    char line[96];
    size_t o = 0U;
    const char *name = bm_crash_reason_name(r->reason);
    (void)memcpy(&line[o], "\r\nCRASH ", 8U);
    o += 8U;
    const size_t nl = strlen(name);
    (void)memcpy(&line[o], name, nl);
    o += nl;
    (void)memcpy(&line[o], " pc=", 4U);
    o += 4U;
    hex32(&line[o], r->pc);
    o += 8U;
    (void)memcpy(&line[o], " lr=", 4U);
    o += 4U;
    hex32(&line[o], (r->reason == BM_CRASH_ASSERT) ? r->assert_lr : r->lr);
    o += 8U;
    (void)memcpy(&line[o], " cfsr=", 6U);
    o += 6U;
    hex32(&line[o], r->cfsr);
    o += 8U;
    (void)memcpy(&line[o], " ctx=", 5U);
    o += 5U;
    for (size_t i = 0U; (i < sizeof r->context) && (r->context[i] != '\0'); i++) {
        line[o++] = r->context[i];
    }
    line[o++] = '\r';
    line[o++] = '\n';
    bm_uart_panic_write(line, o);
}

static void finish_record(bm_crash_record_v1 *r)
{
    if (bm_sys_debugger_attached()) {
        r->flags |= BM_CRASH_FLAG_DEBUGGER;
    }
    bm_crash_seal(r);
    bm_dsb();
}

static bm_fault_hook_t s_fault_hook;

void bm_diag_set_fault_hook(bm_fault_hook_t hook)
{
    s_fault_hook = hook;
}

/* Run the registered hook on a finished record and reseal it. frame is
 * passed only when the record says it was valid. */
static void call_fault_hook(bm_crash_record_v1 *r, const uint32_t *frame)
{
    if (s_fault_hook != NULL) {
        const bool frame_ok = (frame != NULL) && ((r->flags & BM_CRASH_FLAG_FRAME_INVALID) == 0U);
        s_fault_hook(r, frame_ok ? frame : NULL, BM_RD(BM_SCB->ICSR) & BM_SCB_ICSR_VECTACTIVE_Msk);
        bm_crash_seal(r); /* the hook may have added context */
        bm_dsb();
    }
}

/* Called from fault_entry.S on the emergency stack. Touches only core
 * registers, the backup SRAM and the UART (section 6.25 failure modes). */
_Noreturn void bm_fault_c(uint32_t *frame, uint32_t exc_return, uint32_t reason)
{
    bm_crash_ctx_t ctx;
    bm_bkpsram_enable();
    bm_crash_record_v1 *r = bm_diag_bkp_record();
    fill_ctx(&ctx);
    /* MSP at the fault is the frame pointer when the frame was on MSP. */
    if ((exc_return & 4U) == 0U) {
        ctx.msp = (uint32_t)(uintptr_t)frame;
    }
    bm_crash_build(r, frame, (uintptr_t)frame, exc_return, reason, &ctx);
    finish_record(r);
    call_fault_hook(r, frame);
    panic_summary(r);
    if (bm_sys_debugger_attached()) {
        bm_bkpt(); /* BM-FLT-07: only with a debugger, else BKPT escalates */
    }
    bm_sys_reset(BM_SWRESET_CRASH);
}

void bm_diag_record_now(bm_crash_reason_t reason, const uint32_t *frame, uint32_t exc_return)
{
    bm_crash_ctx_t ctx;
    bm_bkpsram_enable();
    bm_crash_record_v1 *r = bm_diag_bkp_record();
    fill_ctx(&ctx);
    bm_crash_build(r, frame, (uintptr_t)frame, exc_return, (uint32_t)reason, &ctx);
    finish_record(r);
}

/* WWDG early wake-up (priority 2): record where the code was stuck, with
 * the interrupted frame's PC, then let the watchdog reset (BM-WDG-06). */
void bm_wwdg_early_hook(const uint32_t *frame, uint32_t exc_return)
{
    bm_diag_record_now(BM_CRASH_WDG_EARLY, frame, exc_return);
    call_fault_hook(bm_diag_bkp_record(), frame);
    bm_bkp_write(BM_BKP_REG_RESET_REASON, BM_RESET_REASON_MARK | (uint32_t)BM_SWRESET_WDG_EARLY);
}

/* Assert storm tracking in BKP7R high half: bits 16 to 23 count assert
 * resets that happened within 60 s of boot. */
#define STORM_SHIFT 16U
#define STORM_MASK  (0xFFUL << STORM_SHIFT)

_Noreturn void bm_assert_failed(uint32_t pc, uint32_t lr, uint32_t line)
{
    bm_crash_ctx_t ctx;
    bm_bkpsram_enable();
    bm_crash_record_v1 *r = bm_diag_bkp_record();
    fill_ctx(&ctx);
    bm_crash_build(r, NULL, 0U, 0U, (uint32_t)BM_CRASH_ASSERT, &ctx);
    r->flags &= (uint16_t)~BM_CRASH_FLAG_FRAME_INVALID; /* no frame by design */
    r->assert_pc = pc;
    r->assert_lr = lr;
    r->assert_line = line;
    r->pc = pc;
    r->lr = lr;
    (void)memcpy(r->context, "assert", 7U);
    finish_record(r);
    call_fault_hook(r, NULL);

    uint32_t v = bm_bkp_read(BM_BKP_REG_CRASH_COUNT);
    uint32_t storm = (v & STORM_MASK) >> STORM_SHIFT;
    storm = (ctx.uptime_ms < 60000U) ? ((storm < 0xFFU) ? (storm + 1U) : storm) : 1U;
    bm_bkp_write(BM_BKP_REG_CRASH_COUNT, (v & ~STORM_MASK) | (storm << STORM_SHIFT));

    panic_summary(r);
    if (bm_sys_debugger_attached()) {
        bm_bkpt();
    }
    bm_sys_reset(BM_SWRESET_ASSERT);
}

void bm_diag_enable_traps(bool debug)
{
    BM_SET(BM_SCB->CCR, BM_SCB_CCR_DIV_0_TRP);
    if (debug) {
        BM_SET(BM_SCB->CCR, BM_SCB_CCR_UNALIGN_TRP);
        /* Imprecise bus faults become precise, at a performance cost. */
        BM_SET(BM_ACTLR->ACTLR, BM_ACTLR_DISDEFWBUF);
    }
    bm_dsb();
    bm_isb();
}

/* ---- crash ring in flash sector 4 ---- */

typedef struct {
    uint32_t commit;
    uint32_t seq;
    bm_crash_record_v1 rec;
} ring_slot_t;
_Static_assert(sizeof(ring_slot_t) <= BM_CRASH_RING_SLOT, "slot holds a record");
_Static_assert((sizeof(ring_slot_t) % 4U) == 0U, "slot is whole words");

#define RING_SLOTS (0x10000UL / BM_CRASH_RING_SLOT)

#if defined(BM_HOST) && BM_HOST
extern uint8_t g_bm_fake_flash[];
#define SLOT_PTR(i) ((const ring_slot_t *)(const void *)&g_bm_fake_flash[0x10000UL + ((i) * BM_CRASH_RING_SLOT)])
#else
#define SLOT_PTR(i) ((const ring_slot_t *)(uintptr_t)(0x08010000UL + ((i) * BM_CRASH_RING_SLOT)))
#endif
#define SLOT_ADDR(i) (0x08010000UL + ((i) * BM_CRASH_RING_SLOT))

static bool slot_committed(uint32_t i)
{
    return SLOT_PTR(i)->commit == BM_CRASH_RING_COMMIT_CRASH;
}

uint32_t bm_diag_ring_count(void)
{
    uint32_t n = 0U;
    for (uint32_t i = 0U; i < RING_SLOTS; i++) {
        if (slot_committed(i)) {
            n++;
        }
    }
    return n;
}

/* When the ring is full, the newest BM_CRASH_RING_KEEP valid records are
 * copied here, the sector is erased and they are written back first, so
 * the oldest records are the ones dropped. This runs from bm_diag_init()
 * at boot (never from the fault path), so a static buffer is safe.
 * A power cut between the erase and the end of the rewrite loses the
 * kept records that were not yet written back; the ring stays valid
 * because each slot's commit word is written last. */
static ring_slot_t s_keep[BM_CRASH_RING_KEEP];

/* Two-phase commit: body first, then the commit word. */
static bm_err_t write_slot(uint32_t i, const ring_slot_t *s)
{
    bm_err_t err = bm_flash_program(SLOT_ADDR(i) + 4U, &((const uint8_t *)s)[4], sizeof *s - 4U);
    if (err == BM_OK) {
        err = bm_flash_program(SLOT_ADDR(i), &s->commit, 4U);
    }
    return err;
}

/* Copy the newest valid committed records into s_keep, oldest first.
 * Returns how many were copied. */
static uint32_t keep_newest(void)
{
    uint32_t picks[BM_CRASH_RING_KEEP];
    uint32_t n = 0U;
    uint32_t below = 0xFFFFFFFFUL;
    while (n < BM_CRASH_RING_KEEP) {
        uint32_t best = RING_SLOTS;
        uint32_t best_seq = 0U;
        for (uint32_t i = 0U; i < RING_SLOTS; i++) {
            const ring_slot_t *s = SLOT_PTR(i);
            if (slot_committed(i) && (s->seq < below) && (s->seq >= best_seq) && bm_crash_valid(&s->rec)) {
                best = i;
                best_seq = s->seq;
            }
        }
        if (best == RING_SLOTS) {
            break;
        }
        picks[n] = best;
        n++;
        below = best_seq;
    }
    for (uint32_t k = 0U; k < n; k++) {
        (void)memcpy(&s_keep[n - 1U - k], SLOT_PTR(picks[k]), sizeof s_keep[0]);
    }
    return n;
}

static bm_err_t ring_store(const bm_crash_record_v1 *rec)
{
    uint32_t free_slot = RING_SLOTS;
    uint32_t max_seq = 0U;
    for (uint32_t i = 0U; i < RING_SLOTS; i++) {
        if (SLOT_PTR(i)->commit != 0xFFFFFFFFUL) {
            if ((SLOT_PTR(i)->commit == BM_CRASH_RING_COMMIT_CRASH) && (SLOT_PTR(i)->seq > max_seq)) {
                max_seq = SLOT_PTR(i)->seq;
            }
        } else if ((free_slot == RING_SLOTS) && bm_flash_is_erased(SLOT_ADDR(i), BM_CRASH_RING_SLOT)) {
            free_slot = i;
        } else {
            /* torn slot: body written, commit missing; skipped */
        }
    }
    if (free_slot == RING_SLOTS) {
        /* Ring full (BM-FLT-08): keep the newest records, erase from normal
         * context, write the kept records back first. */
        const uint32_t kept = keep_newest();
        bm_err_t err = bm_flash_erase_sector(BM_FLASH_CRASH_SECTOR);
        if (err != BM_OK) {
            return err;
        }
        for (uint32_t k = 0U; k < kept; k++) {
            err = write_slot(k, &s_keep[k]);
            if (err != BM_OK) {
                return err;
            }
        }
        free_slot = kept;
    }
    ring_slot_t s;
    s.commit = BM_CRASH_RING_COMMIT_CRASH;
    s.seq = max_seq + 1U;
    s.rec = *rec;
    return write_slot(free_slot, &s);
}

bm_err_t bm_diag_ring_read(uint32_t n, bm_crash_record_v1 *out)
{
    /* n = 0 is the newest record. */
    uint32_t taken_seq = 0xFFFFFFFFUL;
    for (uint32_t k = 0U; k <= n; k++) {
        uint32_t best = RING_SLOTS;
        uint32_t best_seq = 0U;
        for (uint32_t i = 0U; i < RING_SLOTS; i++) {
            if (slot_committed(i) && (SLOT_PTR(i)->seq < taken_seq) && (SLOT_PTR(i)->seq >= best_seq)) {
                best = i;
                best_seq = SLOT_PTR(i)->seq;
            }
        }
        if (best == RING_SLOTS) {
            return BM_ERR_RANGE;
        }
        taken_seq = best_seq;
        if (k == n) {
            (void)memcpy(out, &SLOT_PTR(best)->rec, sizeof *out);
            return bm_crash_valid(out) ? BM_OK : BM_ERR_CRC;
        }
    }
    return BM_ERR_RANGE;
}

bm_err_t bm_diag_ring_clear(void)
{
    return bm_flash_erase_sector(BM_FLASH_CRASH_SECTOR);
}

bm_err_t bm_diag_init(void)
{
    (void)memset(&s_boot, 0, sizeof s_boot);
    bm_bkpsram_enable();

    /* Reset cause (BM-RST-01, BM-PWR-05). */
    const uint32_t csr = BM_RD(BM_RCC->CSR);
    const bool sbf = (BM_RD(BM_PWR->CSR) & BM_PWR_CSR_SBF) != 0U;
    if (sbf) {
        BM_SET(BM_PWR->CR, BM_PWR_CR_CSBF);
    }
    s_boot.raw_csr = csr;
    s_boot.cause = bm_reset_resolve(csr, sbf);
    const uint32_t bkp4 = bm_bkp_read(BM_BKP_REG_RESET_REASON);
    if ((bkp4 & 0xFF000000UL) == BM_RESET_REASON_MARK) {
        s_boot.sw_reason = bkp4 & 0xFFU;
    }
    bm_bkp_write(BM_BKP_REG_RESET_REASON, 0U);
    BM_SET(BM_RCC->CSR, BM_RCC_CSR_RMVF);

    /* Counters in BKP5R to BKP7R (BM-WDG-08). A power-on reset clears the
     * backup domain on this board (VBAT tied to VDD), so counts restart. */
    s_boot.boot_count = bm_bkp_read(BM_BKP_REG_BOOT_COUNT) + 1U;
    bm_bkp_write(BM_BKP_REG_BOOT_COUNT, s_boot.boot_count);
    uint32_t wdg = bm_bkp_read(BM_BKP_REG_WDG_COUNTS);
    if (s_boot.cause == BM_RESET_IWDG) {
        wdg = (wdg & 0xFFFF0000UL) | ((wdg + 1U) & 0xFFFFU);
    } else if (s_boot.cause == BM_RESET_WWDG) {
        wdg = (wdg & 0xFFFFU) | ((wdg + 0x10000UL) & 0xFFFF0000UL);
    } else {
        /* no watchdog reset this time */
    }
    bm_bkp_write(BM_BKP_REG_WDG_COUNTS, wdg);
    s_boot.iwdg_resets = (uint16_t)(wdg & 0xFFFFU);
    s_boot.wwdg_resets = (uint16_t)(wdg >> 16);

    /* Safe mode after an assert storm (section 6.26). */
    uint32_t crashv = bm_bkp_read(BM_BKP_REG_CRASH_COUNT);
    const uint32_t storm = (crashv & STORM_MASK) >> STORM_SHIFT;
    const bool assert_reset = (s_boot.cause == BM_RESET_SOFTWARE) && (s_boot.sw_reason == BM_SWRESET_ASSERT);
    s_boot.safe_mode = assert_reset && (storm >= 3U);
    if (!assert_reset || s_boot.safe_mode) {
        crashv &= ~STORM_MASK;
    }

    /* Crash record: copy to the flash ring, mark consumed (BM-FLT-08).
     * Only a record that reached the ring is consumed and counted; if the
     * store fails the record stays in backup SRAM and the next boot retries
     * it, and the error is returned to the caller. */
    bm_err_t err = BM_OK;
    bm_crash_record_v1 *r = bm_diag_bkp_record();
    if (bm_crash_valid(r) && ((r->flags & BM_CRASH_FLAG_CONSUMED) == 0U)) {
        s_boot.crash_pending = true;
        err = ring_store(r);
        if (err == BM_OK) {
            crashv = (crashv & ~0xFFFFUL) | ((crashv + 1U) & 0xFFFFU);
            r->flags |= BM_CRASH_FLAG_CONSUMED;
            bm_crash_seal(r);
        }
    }
    bm_bkp_write(BM_BKP_REG_CRASH_COUNT, crashv);
    s_boot.crash_count = crashv & 0xFFFFU;
    return err;
}

const bm_diag_boot_t *bm_diag_boot(void)
{
    return &s_boot;
}

bool bm_diag_safe_mode(void)
{
    return s_boot.safe_mode;
}
