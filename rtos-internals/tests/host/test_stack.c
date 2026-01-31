/*
 * test_stack.c - T-HOST-22: painting, high-water marks, canary values and the
 * canary check at switch, which kills the task and keeps scheduling.
 * @verifies TK-STK-01 TK-STK-02 TK-STK-04 TK-STK-07
 */
#include <string.h>

#include "tk_test_util.h"

static tk_tcb_t *killed;
static uint32_t killed_how;

void tk_overflow_hook(tk_tcb_t *t, uint32_t how)
{
    killed = t;
    killed_how = how;
}

void setUp(void)
{
    killed = NULL;
    killed_how = 0;
    tk_stack_set_seed(0x12345678u);
    tt_reset();
}
void tearDown(void) {}

static void test_painting_and_canary_layout(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    for (uint32_t i = 0; i < TK_CANARY_WORDS; i++) {
        TEST_ASSERT_EQUAL_HEX32(0x12345678u ^ a->index, a->stack_base[i]);
    }
    for (uint32_t i = TK_CANARY_WORDS; i < TT_STACK_WORDS; i++) {
        TEST_ASSERT_EQUAL_HEX32(TK_STACK_PAINT, a->stack_base[i]);
    }
    TEST_ASSERT_TRUE(tk_stack_canary_ok(a));
    TEST_ASSERT_EQUAL_UINT32(TT_STACK_WORDS - TK_CANARY_WORDS - TK_GUARD_WORDS, tk_stack_hwm(a));
}

static void test_canaries_differ_per_task(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 5);
    TEST_ASSERT_NOT_EQUAL(a->stack_base[0], b->stack_base[0]);
}

static void test_high_water_mark(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    uint32_t usable = TT_STACK_WORDS - TK_CANARY_WORDS - TK_GUARD_WORDS;
    /* simulate the deepest call reaching 40 words below the top */
    for (uint32_t i = TT_STACK_WORDS - 40u; i < TT_STACK_WORDS; i++) {
        a->stack_base[i] = 0u;
    }
    TEST_ASSERT_EQUAL_UINT32(usable - 40u, tk_stack_hwm(a));
    /* a value equal to the paint pattern deeper down is not counted as used */
    a->stack_base[TT_STACK_WORDS - 60u] = 0xDEADBEEFu;
    TEST_ASSERT_EQUAL_UINT32(usable - 60u, tk_stack_hwm(a));
}

static void test_canary_detected_at_switch(void)
{
    tk_tcb_t *a = tt_task(0, "a", 6);
    tk_tcb_t *b = tt_task(1, "b", 5);
    sim_start();
    TT_AS(a);
    a->stack_base[3] = 0u; /* the overflow wrote below the guard */
    tk_yield();            /* switch-out runs the check */
    TEST_ASSERT_EQUAL_PTR(a, killed);
    TEST_ASSERT_EQUAL_UINT32(TK_OVF_CANARY, killed_how);
    TEST_ASSERT_EQUAL_INT(TK_DEAD, a->state);
    TT_AS(b); /* the others keep running */
    TEST_ASSERT_EQUAL_UINT32(1, tk_kstats()->overflows);
    TEST_ASSERT_NOT_NULL(strstr(sim_out, "stack overflow in a (canary)"));
}

static void test_saved_sp_out_of_range(void)
{
    tk_tcb_t *a = tt_task(0, "a", 6);
    (void)tt_task(1, "b", 5);
    sim_start();
    a->sp = a->stack_base - 4;
    tk_yield();
    TEST_ASSERT_EQUAL_UINT32(TK_OVF_SPRANGE, killed_how);
    TEST_ASSERT_EQUAL_INT(TK_DEAD, a->state);
}

static void test_blocked_task_overflow_removed_from_lists(void)
{
    tk_tcb_t *a = tt_task(0, "a", 6);
    (void)tt_task(1, "b", 5);
    static tk_sem_t s;
    tk_sem_init(&s, 0, 1);
    sim_start();
    a->stack_base[0] ^= 1u;
    (void)tk_sem_take(&s, 10); /* blocks; switch-out finds the canary broken */
    TEST_ASSERT_EQUAL_INT(TK_DEAD, a->state);
    TEST_ASSERT_TRUE(tk_list_empty(&s.waiters));
    TEST_ASSERT_TRUE(tk_list_empty(&tk_sched.delay_list));
}

static void test_guard_alignment_asserted(void)
{
    static uint32_t raw[TT_STACK_WORDS + 8] __attribute__((aligned(32)));
    static tk_tcb_t t;
    TT_EXPECT_ASSERT((void)tk_task_create(&t, "odd", NULL, NULL, &raw[1], TT_STACK_WORDS, 4));
}

static void test_msp_hwm(void) { TEST_ASSERT_EQUAL_UINT32(64, tk_msp_hwm()); }

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_painting_and_canary_layout);
    RUN_TEST(test_canaries_differ_per_task);
    RUN_TEST(test_high_water_mark);
    RUN_TEST(test_canary_detected_at_switch);
    RUN_TEST(test_saved_sp_out_of_range);
    RUN_TEST(test_blocked_task_overflow_removed_from_lists);
    RUN_TEST(test_guard_alignment_asserted);
    RUN_TEST(test_msp_hwm);
    return UNITY_END();
}
