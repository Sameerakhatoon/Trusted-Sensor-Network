/* SPDX-License-Identifier: Apache-2.0 */
/* UT-TIME-01, UT-TIME-02: wrap-safe deadlines and the 20 ms debounce. */
#include "unity.h"

#include "bm_time.h"
#include "test_support.h"

void setUp(void)
{
    bm_test_reset();
}

void tearDown(void)
{
}

/* UT-TIME-01: elapsed and deadline across the 2^32 wrap. */
static void test_UT_TIME_01_wrap(void)
{
    const uint32_t start = 0xFFFFFFF0UL;
    TEST_ASSERT_EQUAL_UINT32(0x20U, bm_time_elapsed(start, 0x10U));
    TEST_ASSERT_FALSE(bm_deadline_passed(start, 0x21U, 0x10U));
    TEST_ASSERT_TRUE(bm_deadline_passed(start, 0x20U, 0x10U));
    TEST_ASSERT_TRUE(bm_deadline_passed(start, 0x10U, 0x0U));
    TEST_ASSERT_FALSE(bm_deadline_passed(0xFFFFFFFFUL, 2U, 0x0U));
    TEST_ASSERT_TRUE(bm_deadline_passed(0U, 0U, 0U));
}

static void run(bm_debounce_t *d, bool raw, uint32_t ms, uint32_t *changes, bool *last)
{
    for (uint32_t i = 0; i < ms; i++) {
        bool p = false;
        if (bm_debounce_update(d, raw, &p)) {
            (*changes)++;
            *last = p;
        }
    }
}

/* UT-TIME-02: bounces shorter than 20 ms are ignored; one press is one change. */
static void test_UT_TIME_02_debounce(void)
{
    bm_debounce_t d = {false, false, 0};
    uint32_t changes = 0;
    bool last = false;
    /* Bounce: 3 ms high, 2 ms low, 5 ms high, 1 ms low, then stable high. */
    run(&d, true, 3, &changes, &last);
    run(&d, false, 2, &changes, &last);
    run(&d, true, 5, &changes, &last);
    run(&d, false, 1, &changes, &last);
    TEST_ASSERT_EQUAL(0, changes);
    run(&d, true, 19, &changes, &last);
    TEST_ASSERT_EQUAL(0, changes);
    run(&d, true, 2, &changes, &last);
    TEST_ASSERT_EQUAL(1, changes);
    TEST_ASSERT_TRUE(last);
    run(&d, true, 200, &changes, &last);
    TEST_ASSERT_EQUAL(1, changes);
    /* Release with bounce. */
    run(&d, false, 4, &changes, &last);
    run(&d, true, 1, &changes, &last);
    run(&d, false, 25, &changes, &last);
    TEST_ASSERT_EQUAL(2, changes);
    TEST_ASSERT_FALSE(last);
}

static uint32_t s_hook_calls;
static void hook(uint32_t now)
{
    (void)now;
    s_hook_calls++;
}

/* SysTick backend: 1 kHz reload from 168 MHz, hooks run every tick. */
static void test_UT_TIME_01_systick(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_time_init());
    TEST_ASSERT_EQUAL(BM_OK, bm_time_add_hook(hook));
    TEST_ASSERT_EQUAL(BM_OK, bm_time_add_hook(hook)); /* idempotent */
    const uint32_t t0 = bm_time_ms();
    for (int i = 0; i < 5; i++) {
        bm_time_tick_isr();
    }
    TEST_ASSERT_EQUAL_UINT32(5U, bm_time_ms() - t0);
    TEST_ASSERT_EQUAL_UINT32(5U, s_hook_calls);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_time_add_hook(NULL));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_TIME_01_wrap);
    RUN_TEST(test_UT_TIME_02_debounce);
    RUN_TEST(test_UT_TIME_01_systick);
    return UNITY_END();
}
