/* SPDX-License-Identifier: Apache-2.0 */
/* UT-FLT-01 (fault hook): the RTOS hook runs after the crash record is built
 * and before the reset, receives the exception number, may add context, and
 * the record stays valid; with no hook the path is unchanged. */
#include <setjmp.h>
#include <string.h>

#include "unity.h"

#include "bm_core_regs.h"
#include "bm_crash.h"
#include "bm_diag.h"
#include "bm_regs.h"
#include "regs_fake.h"
#include "test_support.h"

static jmp_buf s_reset;
static int s_calls;
static uint32_t s_exc;
static const uint32_t *s_frame;
static bool s_record_valid_in_hook;

static void hook(bm_crash_record_v1 *rec, const uint32_t *frame, uint32_t exc_number)
{
    s_calls++;
    s_exc = exc_number;
    s_frame = frame;
    s_record_valid_in_hook = bm_crash_valid(rec);
    memcpy(rec->context, "task:sensor", 12);
}

void setUp(void)
{
    bm_test_reset();
    g_fake_reset_jmp = &s_reset;
    s_calls = 0;
    s_exc = 0;
    bm_diag_set_fault_hook(NULL);
}

void tearDown(void)
{
}

static void run_fault(uint32_t vectactive)
{
    static uint32_t frame[26];
    bm_fake_put(0xE000ED04UL, vectactive); /* ICSR.VECTACTIVE */
    bm_fake_put(0xE000ED28UL, BM_CFSR_UNDEFINSTR);
    if (setjmp(s_reset) == 0) {
        bm_fault_c(frame, 0xFFFFFFF9UL, 4U); /* UsageFault entry */
    }
}

static void test_fault_hook_called_before_reset_with_exception_number(void)
{
    bm_diag_set_fault_hook(hook);
    run_fault(6U);
    TEST_ASSERT_EQUAL_INT(1, s_calls);
    TEST_ASSERT_EQUAL_UINT32(6U, s_exc);
    TEST_ASSERT_TRUE(s_record_valid_in_hook);
    /* Host buffers lie outside CCM and SRAM, so the frame is flagged
     * invalid and the hook gets NULL rather than an untrusted pointer. */
    TEST_ASSERT_NULL(s_frame);
    const bm_crash_record_v1 *r = bm_diag_bkp_record();
    TEST_ASSERT_TRUE(bm_crash_valid(r));
    TEST_ASSERT_EQUAL_STRING("task:sensor", r->context);
    TEST_ASSERT_EQUAL_UINT16(BM_CRASH_USAGEFAULT, r->reason);
    TEST_ASSERT_NOT_EQUAL(0U, bm_fake_get(0xE000ED0CUL) & 0x4U); /* SYSRESETREQ */
}

static void test_no_hook_keeps_bare_metal_behaviour(void)
{
    run_fault(3U);
    TEST_ASSERT_EQUAL_INT(0, s_calls);
    const bm_crash_record_v1 *r = bm_diag_bkp_record();
    TEST_ASSERT_TRUE(bm_crash_valid(r));
    TEST_ASSERT_NOT_EQUAL(0U, bm_fake_get(0xE000ED0CUL) & 0x4U);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fault_hook_called_before_reset_with_exception_number);
    RUN_TEST(test_no_hook_keeps_bare_metal_behaviour);
    return UNITY_END();
}
