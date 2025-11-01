/* SPDX-License-Identifier: Apache-2.0 */
/* UT-FLT-01 to UT-FLT-04, FI-FLT-09, UT-AST-01, UT-RST-01: crash record
 * construction and decoding, the assert path, reset cause resolution, and
 * the boot-time copy of a record into the flash crash ring. */
#include <setjmp.h>
#include <stddef.h>
#include <string.h>

#include "unity.h"

#include "bm_assert.h"
#include "bm_bkp_map.h"
#include "bm_core_regs.h"
#include "bm_crash.h"
#include "bm_diag.h"
#include "bm_flash.h"
#include "bm_regs.h"
#include "test_support.h"

extern uint8_t g_bm_fake_flash[];

static bm_crash_ctx_t ctx(void)
{
    bm_crash_ctx_t c;
    memset(&c, 0, sizeof c);
    c.msp = 0x1000F000UL;
    c.cfsr = BM_CFSR_UNDEFINSTR;
    c.hfsr = 0;
    c.mmfar = 0xDEADBEEFUL;
    c.bfar = 0xFEEDFACEUL;
    c.uptime_ms = 1234;
    c.boot_count = 7;
    c.ccm_start = 0x10000000UL;
    c.ccm_end = 0x10010000UL;
    c.sram_start = 0x20000000UL;
    c.sram_end = 0x20020000UL;
    c.guard_start = 0x1000DF00UL;
    c.guard_end = 0x1000E000UL;
    return c;
}

void setUp(void)
{
    bm_test_reset();
}

void tearDown(void)
{
}

/* UT-FLT-01: field placement, CRC, stack clipping, MMFAR/BFAR validity. */
static void test_UT_FLT_01_build(void)
{
    uint32_t frame[64];
    for (uint32_t i = 0; i < 64; i++) {
        frame[i] = 0x100U + i;
    }
    frame[6] = 0x08001A3CUL; /* pc */
    frame[5] = 0x08001B11UL; /* lr */
    frame[7] = 0x01000000UL; /* xpsr, thread mode */
    const bm_crash_ctx_t c = ctx();
    bm_crash_record_v1 r;
    bm_crash_build(&r, frame, 0x1000FFE0UL, 0xFFFFFFF9UL, BM_CRASH_USAGEFAULT, &c);
    bm_crash_seal(&r);
    TEST_ASSERT_TRUE(bm_crash_valid(&r));
    TEST_ASSERT_EQUAL_HEX32(BM_CRASH_MAGIC, r.magic);
    TEST_ASSERT_EQUAL_UINT32(416, r.size);
    TEST_ASSERT_EQUAL_UINT16(BM_CRASH_USAGEFAULT, r.reason);
    TEST_ASSERT_EQUAL_HEX32(0x08001A3CUL, r.pc);
    TEST_ASSERT_EQUAL_HEX32(0x08001B11UL, r.lr);
    TEST_ASSERT_EQUAL_HEX32(0x100UL, r.r0);
    TEST_ASSERT_EQUAL_HEX32(0x104UL, r.r12);
    TEST_ASSERT_EQUAL_HEX32(0, r.mmfar); /* MMARVALID clear */
    TEST_ASSERT_EQUAL_HEX32(0, r.bfar);
    TEST_ASSERT_EQUAL_STRING("main", r.context);
    TEST_ASSERT_EQUAL_UINT16(32, r.stack_len); /* clipped at the end of CCM */
    TEST_ASSERT_EQUAL_HEX32(0x1000FFE0UL, r.stack_base);
    TEST_ASSERT_EQUAL_HEX32(0x104UL, r.stack[4]);
    TEST_ASSERT_EQUAL_HEX32(0x01000000UL, r.stack[7]);
    TEST_ASSERT_EQUAL_HEX32(0, r.stack[8]);
    /* Any change breaks the CRC. */
    r.pc ^= 1U;
    TEST_ASSERT_FALSE(bm_crash_valid(&r));
    /* Byte offsets used by tools/bmtool/bmtool/crash.py. */
    TEST_ASSERT_EQUAL(88, offsetof(bm_crash_record_v1, pc));
    TEST_ASSERT_EQUAL(136, offsetof(bm_crash_record_v1, context));
}

static void test_UT_FLT_01_valid_addresses_and_irq_context(void)
{
    uint32_t frame[64] = {0};
    frame[7] = 0x01000000UL | (16U + 38U); /* in the USART2 handler */
    bm_crash_ctx_t c = ctx();
    c.cfsr = BM_CFSR_DACCVIOL | BM_CFSR_MMARVALID;
    bm_crash_record_v1 r;
    bm_crash_build(&r, frame, 0x20001000UL, 0xFFFFFFF1UL, BM_CRASH_MEMMANAGE, &c);
    TEST_ASSERT_EQUAL_HEX32(0xDEADBEEFUL, r.mmfar);
    TEST_ASSERT_EQUAL_STRING("irq 038", r.context);
    TEST_ASSERT_EQUAL_UINT16(256, r.stack_len);
}

/* UT-FLT-01: invalid frames are flagged and never read. */
static void test_UT_FLT_01_invalid_frames(void)
{
    const bm_crash_ctx_t c = ctx();
    bm_crash_record_v1 r;
    bm_crash_build(&r, NULL, 0, 0xFFFFFFF9UL, BM_CRASH_HARDFAULT | BM_FAULT_ENTRY_FRAME_INVALID, &c);
    TEST_ASSERT_TRUE(r.flags & BM_CRASH_FLAG_FRAME_INVALID);
    uint32_t frame[64] = {0};
    bm_crash_build(&r, frame, 0x1000DF80UL, 0xFFFFFFF9UL, BM_CRASH_MEMMANAGE, &c); /* inside the guard */
    TEST_ASSERT_TRUE(r.flags & BM_CRASH_FLAG_GUARD_HIT);
    TEST_ASSERT_TRUE(r.flags & BM_CRASH_FLAG_FRAME_INVALID);
    bm_crash_build(&r, frame, 0x30000000UL, 0xFFFFFFF9UL, BM_CRASH_BUSFAULT, &c); /* not RAM */
    TEST_ASSERT_TRUE(r.flags & BM_CRASH_FLAG_FRAME_INVALID);
    bm_crash_ctx_t c2 = ctx();
    c2.cfsr = BM_CFSR_MSTKERR;
    bm_crash_build(&r, frame, 0x1000F000UL, 0xFFFFFFF9UL, BM_CRASH_MEMMANAGE, &c2);
    TEST_ASSERT_TRUE(r.flags & BM_CRASH_FLAG_FRAME_INVALID);
}

/* UT-FLT-02: an extended frame (EXC_RETURN bit 4 = 0) keeps the integer
 * registers at the same offsets and sets FPU_FRAME. */
static void test_UT_FLT_02_extended_frame(void)
{
    uint32_t frame[64] = {0};
    frame[6] = 0x08000ABCUL;
    frame[8] = 0x3F800000UL; /* s0 = 1.0f */
    const bm_crash_ctx_t c = ctx();
    bm_crash_record_v1 r;
    bm_crash_build(&r, frame, 0x1000F000UL, 0xFFFFFFE9UL, BM_CRASH_USAGEFAULT, &c);
    TEST_ASSERT_TRUE(r.flags & BM_CRASH_FLAG_FPU_FRAME);
    TEST_ASSERT_EQUAL_HEX32(0x08000ABCUL, r.pc);
    bm_crash_build(&r, frame, 0x1000F000UL, 0xFFFFFFF9UL, BM_CRASH_USAGEFAULT, &c);
    TEST_ASSERT_FALSE(r.flags & BM_CRASH_FLAG_FPU_FRAME);
    TEST_ASSERT_EQUAL_HEX32(0x08000ABCUL, r.pc);
    /* An extended frame needs 104 bytes: 0x1000FFA0 leaves only 96. */
    bm_crash_build(&r, frame, 0x1000FFA0UL, 0xFFFFFFE9UL, BM_CRASH_USAGEFAULT, &c);
    TEST_ASSERT_TRUE(r.flags & BM_CRASH_FLAG_FRAME_INVALID);
}

/* UT-FLT-03: every CFSR and HFSR bit has a name. */
static void test_UT_FLT_03_decode(void)
{
    char buf[400];
    TEST_ASSERT_EQUAL_UINT32(19, bm_crash_decode_cfsr(0x033FBFBFUL, buf, sizeof buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "IACCVIOL"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "DIVBYZERO"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "BFARVALID"));
    TEST_ASSERT_EQUAL_UINT32(3, bm_crash_decode_hfsr(0xC0000002UL, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("VECTTBL FORCED DEBUGEVT", buf);
    TEST_ASSERT_EQUAL_UINT32(2, bm_crash_decode_cfsr(BM_CFSR_PRECISERR | BM_CFSR_BFARVALID, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("PRECISERR BFARVALID", buf);
    TEST_ASSERT_EQUAL_STRING("ASSERT", bm_crash_reason_name(BM_CRASH_ASSERT));
    TEST_ASSERT_EQUAL_STRING("UNKNOWN", bm_crash_reason_name(99));
}

/* UT-RST-01: the documented priority order over flag sets seen on silicon. */
static void test_UT_RST_01_resolve(void)
{
    TEST_ASSERT_EQUAL(BM_RESET_POR, bm_reset_resolve(0x0E000000UL, false)); /* POR + PIN + BOR */
    TEST_ASSERT_EQUAL(BM_RESET_BOR, bm_reset_resolve(0x06000000UL, false));
    TEST_ASSERT_EQUAL(BM_RESET_IWDG, bm_reset_resolve(0x24000000UL, false));
    TEST_ASSERT_EQUAL(BM_RESET_WWDG, bm_reset_resolve(0x44000000UL, false));
    TEST_ASSERT_EQUAL(BM_RESET_SOFTWARE, bm_reset_resolve(0x14000000UL, false));
    TEST_ASSERT_EQUAL(BM_RESET_LOWPOWER, bm_reset_resolve(0x84000000UL, false));
    TEST_ASSERT_EQUAL(BM_RESET_PIN, bm_reset_resolve(0x04000000UL, false));
    TEST_ASSERT_EQUAL(BM_RESET_IWDG, bm_reset_resolve(0x34000000UL, false)); /* IWDG beats software */
    TEST_ASSERT_EQUAL(BM_RESET_STANDBY_WAKE, bm_reset_resolve(0x04000000UL, true));
    TEST_ASSERT_EQUAL(BM_RESET_POR, bm_reset_resolve(0x0C000000UL, true));
    TEST_ASSERT_EQUAL(BM_RESET_UNKNOWN, bm_reset_resolve(0, false));
    TEST_ASSERT_EQUAL_STRING("WWDG", bm_reset_cause_name(BM_RESET_WWDG));
}

/* UT-AST-01: BM_ASSERT captures PC, LR and line and resets with the reason. */
static void test_UT_AST_01_assert(void)
{
    jmp_buf jb;
    volatile int line = 0;
    g_fake_reset_jmp = &jb;
    if (setjmp(jb) == 0) {
        line = __LINE__ + 1;
        BM_ASSERT(line == 0);
        TEST_FAIL_MESSAGE("assert returned");
    }
    g_fake_reset_jmp = NULL;
    const bm_crash_record_v1 *r = bm_diag_bkp_record();
    TEST_ASSERT_TRUE(bm_crash_valid(r));
    TEST_ASSERT_EQUAL_UINT16(BM_CRASH_ASSERT, r->reason);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)line, r->assert_line);
    TEST_ASSERT_EQUAL_HEX32(0x08001234UL, r->assert_pc); /* host stub PC */
    TEST_ASSERT_NOT_EQUAL(0, r->assert_lr);
    TEST_ASSERT_EQUAL_STRING("assert", r->context);
    TEST_ASSERT_EQUAL_HEX32(BM_RESET_REASON_MARK | BM_SWRESET_ASSERT, bm_fake_get(BM_RTC_BASE + 0x50U + 4U * 4U));
    TEST_ASSERT_TRUE(bm_fake_get(0xE000ED0CUL) & BM_SCB_AIRCR_SYSRESETREQ);
}

/* BM-FLT-08: a record whose copy to the flash ring fails is not consumed or
 * counted; the next boot retries it. */
static void test_UT_FLT_01_boot_copy_retry(void)
{
    memset(g_bm_fake_flash, 0xFF, 0x100000);
    jmp_buf jb;
    g_fake_reset_jmp = &jb;
    if (setjmp(jb) == 0) {
        bm_assert_failed(0x08000100UL, 0x08000201UL, 78);
    }
    g_fake_reset_jmp = NULL;
    bm_fake_put(BM_RCC_BASE + 0x74U, BM_RCC_CSR_SFTRSTF | BM_RCC_CSR_PINRSTF);
    /* Sector 4 has no erased slot, so the store must erase it, and the
     * erase fails with a programming error. */
    memset(&g_bm_fake_flash[0x10000], 0x00, 0x10000);
    g_test_hw.flash_sr_on_op = BM_FLASH_SR_PGPERR;
    TEST_ASSERT_NOT_EQUAL(BM_OK, bm_diag_init());
    TEST_ASSERT_TRUE(bm_diag_boot()->crash_pending);
    TEST_ASSERT_EQUAL_UINT32(0, bm_diag_boot()->crash_count);
    TEST_ASSERT_FALSE(bm_diag_bkp_record()->flags & BM_CRASH_FLAG_CONSUMED);
    TEST_ASSERT_TRUE(bm_crash_valid(bm_diag_bkp_record()));

    /* Next boot, flash healthy again: the same record is stored. */
    g_test_hw.flash_sr_on_op = 0U;
    bm_fake_put(BM_FLASHIF_BASE + 0x0CU, 0U);
    bm_fake_put(BM_RCC_BASE + 0x74U, BM_RCC_CSR_PINRSTF);
    TEST_ASSERT_EQUAL(BM_OK, bm_diag_init());
    TEST_ASSERT_EQUAL_UINT32(1, bm_diag_boot()->crash_count);
    TEST_ASSERT_TRUE(bm_diag_bkp_record()->flags & BM_CRASH_FLAG_CONSUMED);
    TEST_ASSERT_EQUAL_UINT32(1, bm_diag_ring_count());
    bm_crash_record_v1 r;
    TEST_ASSERT_EQUAL(BM_OK, bm_diag_ring_read(0, &r));
    TEST_ASSERT_EQUAL_UINT32(78, r.assert_line);
}

/* One crash, then the boot that copies it into the ring. */
static bm_err_t crash_and_boot(uint32_t line)
{
    jmp_buf jb;
    g_fake_reset_jmp = &jb;
    if (setjmp(jb) == 0) {
        bm_assert_failed(0x08000100UL, 0x08000201UL, line);
    }
    g_fake_reset_jmp = NULL;
    bm_fake_put(BM_RCC_BASE + 0x74U, BM_RCC_CSR_SFTRSTF | BM_RCC_CSR_PINRSTF);
    return bm_diag_init();
}

/* UT-FLT-04 (BM-FLT-08): a full ring keeps the newest records. 64 records
 * fill the ring; the 65th erases the sector, writes back the newest 8 and
 * adds itself, so the ring holds the 9 newest in order. */
static void test_UT_FLT_04_ring_full_keeps_newest(void)
{
    memset(g_bm_fake_flash, 0xFF, 0x100000);
    for (uint32_t k = 1U; k <= 64U; k++) {
        TEST_ASSERT_EQUAL(BM_OK, crash_and_boot(k));
    }
    TEST_ASSERT_EQUAL_UINT32(64, bm_diag_ring_count());
    TEST_ASSERT_EQUAL(BM_OK, crash_and_boot(65U));
    TEST_ASSERT_EQUAL_UINT32(BM_CRASH_RING_KEEP + 1U, bm_diag_ring_count());
    for (uint32_t n = 0U; n <= BM_CRASH_RING_KEEP; n++) {
        bm_crash_record_v1 r;
        TEST_ASSERT_EQUAL(BM_OK, bm_diag_ring_read(n, &r));
        TEST_ASSERT_EQUAL_UINT32(65U - n, r.assert_line);
    }
    bm_crash_record_v1 r;
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_diag_ring_read(BM_CRASH_RING_KEEP + 1U, &r));
    /* The ring keeps going after the wrap. */
    TEST_ASSERT_EQUAL(BM_OK, crash_and_boot(66U));
    TEST_ASSERT_EQUAL_UINT32(BM_CRASH_RING_KEEP + 2U, bm_diag_ring_count());
    TEST_ASSERT_EQUAL(BM_OK, bm_diag_ring_read(0, &r));
    TEST_ASSERT_EQUAL_UINT32(66U, r.assert_line);
}

static uint32_t s_cut_after_words;

/* Power cut model: once the flash driver has programmed s_cut_after_words
 * words, every FLASH_SR read reports a programming error, so nothing more
 * is written. */
static void cut_hook(uint32_t addr, uint32_t *value)
{
    if (addr == BM_FLASHIF_BASE + 0x0CU) {
        bm_flash_stats_t st;
        bm_flash_get_stats(&st);
        if (st.words_programmed >= s_cut_after_words) {
            *value |= BM_FLASH_SR_PGPERR;
        }
    }
}

/* FI-FLT-09 on the host (BM-FLT-08): power is cut while the kept records
 * are written back after the erase. The ring stays valid: every committed
 * slot reads back with a good CRC, a half-written slot is skipped, and the
 * record being stored is still in backup SRAM and lands on the next boot. */
static void test_FI_FLT_09_cut_during_rewrite(void)
{
    memset(g_bm_fake_flash, 0xFF, 0x100000);
    for (uint32_t k = 1U; k <= 64U; k++) {
        TEST_ASSERT_EQUAL(BM_OK, crash_and_boot(k));
    }
    bm_flash_stats_t st;
    bm_flash_get_stats(&st);
    /* Cut in the middle of the fourth kept record's body. */
    const uint32_t slot_words = (uint32_t)(sizeof(bm_crash_record_v1) + 8U) / 4U;
    s_cut_after_words = st.words_programmed + (3U * slot_words) + (slot_words / 2U);
    bm_fake_set_read_hook(cut_hook);
    TEST_ASSERT_NOT_EQUAL(BM_OK, crash_and_boot(65U));
    bm_fake_set_read_hook(NULL);
    const uint32_t n = bm_diag_ring_count();
    TEST_ASSERT_EQUAL_UINT32(3, n);
    for (uint32_t i = 0U; i < n; i++) {
        bm_crash_record_v1 r;
        TEST_ASSERT_EQUAL(BM_OK, bm_diag_ring_read(i, &r));
        TEST_ASSERT_EQUAL_UINT32(59U - i, r.assert_line); /* 57, 58, 59 were rewritten */
    }
    TEST_ASSERT_FALSE(bm_diag_bkp_record()->flags & BM_CRASH_FLAG_CONSUMED);
    /* Next boot, power stays on: the pending record is stored after the
     * torn slot, and the ring reads back in order. */
    bm_fake_put(BM_RCC_BASE + 0x74U, BM_RCC_CSR_PINRSTF);
    TEST_ASSERT_EQUAL(BM_OK, bm_diag_init());
    TEST_ASSERT_EQUAL_UINT32(4, bm_diag_ring_count());
    bm_crash_record_v1 r;
    TEST_ASSERT_EQUAL(BM_OK, bm_diag_ring_read(0, &r));
    TEST_ASSERT_EQUAL_UINT32(65U, r.assert_line);
    TEST_ASSERT_EQUAL(BM_OK, bm_diag_ring_read(1, &r));
    TEST_ASSERT_EQUAL_UINT32(59U, r.assert_line);
}

/* BM-FLT-08 on the host: the next boot copies the record into the flash
 * ring, marks it consumed and counts it; the assert storm counter works. */
static void test_UT_FLT_01_boot_copy(void)
{
    memset(g_bm_fake_flash, 0xFF, 0x100000);
    jmp_buf jb;
    g_fake_reset_jmp = &jb;
    if (setjmp(jb) == 0) {
        bm_assert_failed(0x08000100UL, 0x08000201UL, 77);
    }
    g_fake_reset_jmp = NULL;
    bm_fake_put(BM_RCC_BASE + 0x74U, BM_RCC_CSR_SFTRSTF | BM_RCC_CSR_PINRSTF);
    TEST_ASSERT_EQUAL(BM_OK, bm_diag_init());
    const bm_diag_boot_t *b = bm_diag_boot();
    TEST_ASSERT_EQUAL(BM_RESET_SOFTWARE, b->cause);
    TEST_ASSERT_EQUAL_UINT32(BM_SWRESET_ASSERT, b->sw_reason);
    TEST_ASSERT_TRUE(b->crash_pending);
    TEST_ASSERT_EQUAL_UINT32(1, b->crash_count);
    TEST_ASSERT_FALSE(b->safe_mode);
    TEST_ASSERT_TRUE(bm_diag_bkp_record()->flags & BM_CRASH_FLAG_CONSUMED);
    TEST_ASSERT_EQUAL_UINT32(1, bm_diag_ring_count());
    bm_crash_record_v1 r;
    TEST_ASSERT_EQUAL(BM_OK, bm_diag_ring_read(0, &r));
    TEST_ASSERT_EQUAL_UINT32(77, r.assert_line);
    /* RMVF written to clear the flags. */
    TEST_ASSERT_TRUE(bm_fake_log_find(0, BM_RCC_BASE + 0x74U, BM_RCC_CSR_RMVF, BM_RCC_CSR_RMVF) >= 0);
    /* Second boot: nothing new to copy. */
    TEST_ASSERT_EQUAL(BM_OK, bm_diag_init());
    TEST_ASSERT_FALSE(bm_diag_boot()->crash_pending);
    TEST_ASSERT_EQUAL_UINT32(1, bm_diag_ring_count());
    TEST_ASSERT_EQUAL(BM_ERR_RANGE, bm_diag_ring_read(1, &r));
}

/* Three assert resets within 60 s of boot enter safe mode (section 6.26). */
static void test_UT_AST_01_storm(void)
{
    memset(g_bm_fake_flash, 0xFF, 0x100000);
    for (volatile int i = 0; i < 3; i++) {
        jmp_buf jb;
        g_fake_reset_jmp = &jb;
        if (setjmp(jb) == 0) {
            bm_assert_failed(0x08000100UL, 0x08000201UL, 10);
        }
        g_fake_reset_jmp = NULL;
        bm_fake_put(BM_RCC_BASE + 0x74U, BM_RCC_CSR_SFTRSTF | BM_RCC_CSR_PINRSTF);
        TEST_ASSERT_EQUAL(BM_OK, bm_diag_init());
    }
    TEST_ASSERT_TRUE(bm_diag_safe_mode());
    bm_fake_put(BM_RCC_BASE + 0x74U, BM_RCC_CSR_PINRSTF);
    TEST_ASSERT_EQUAL(BM_OK, bm_diag_init());
    TEST_ASSERT_FALSE(bm_diag_safe_mode());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_FLT_01_build);
    RUN_TEST(test_UT_FLT_01_valid_addresses_and_irq_context);
    RUN_TEST(test_UT_FLT_01_invalid_frames);
    RUN_TEST(test_UT_FLT_02_extended_frame);
    RUN_TEST(test_UT_FLT_03_decode);
    RUN_TEST(test_UT_RST_01_resolve);
    RUN_TEST(test_UT_AST_01_assert);
    RUN_TEST(test_UT_FLT_01_boot_copy);
    RUN_TEST(test_UT_FLT_01_boot_copy_retry);
    RUN_TEST(test_UT_FLT_04_ring_full_keeps_newest);
    RUN_TEST(test_FI_FLT_09_cut_during_rewrite);
    RUN_TEST(test_UT_AST_01_storm);
    return UNITY_END();
}
