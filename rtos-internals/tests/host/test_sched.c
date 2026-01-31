/*
 * test_sched.c - T-HOST-01 (ready bitmap and selection) and T-HOST-02 (round
 * robin, slices, FIFO on re-ready).
 * @verifies TK-SCH-01 TK-SCH-02 TK-SCH-04 TK-SCH-05 TK-SCH-06
 */
#include "tk_test_util.h"

void setUp(void) { tt_reset(); }
void tearDown(void) {}

/* T-HOST-01: every subset of five representative priorities. */
static void test_highest_ready_all_patterns(void)
{
    static const uint8_t prios[5] = {1, 7, 15, 23, 31};
    static const char *const names[5] = {"p1", "p7", "p15", "p23", "p31"};
    for (uint32_t pattern = 0; pattern < 32u; pattern++) {
        tt_reset();
        uint8_t expect = 0;
        const char *expect_name = "idle";
        for (int b = 0; b < 5; b++) {
            if ((pattern & (1u << b)) != 0u) {
                (void)tt_task(b, names[b], prios[b]);
                expect = prios[b];
                expect_name = names[b];
            }
        }
        TEST_ASSERT_EQUAL_UINT32(expect, tk_highest_ready());
        sim_start();
        TEST_ASSERT_EQUAL_STRING(expect_name, tk_current->name);
        TEST_ASSERT_EQUAL_INT(TK_RUNNING, tk_current->state);
    }
}

static void test_every_single_priority(void)
{
    for (uint8_t p = 1; p <= 31u; p++) {
        tt_reset();
        tk_tcb_t *t = tt_task(0, "only", p);
        TEST_ASSERT_EQUAL_HEX32((1u << p) | 1u, tk_sched.ready_map);
        TEST_ASSERT_EQUAL_UINT32(p, tk_highest_ready());
        sim_start();
        TEST_ASSERT_EQUAL_PTR(t, tk_current);
    }
}

static void test_insert_remove_keeps_map(void)
{
    tk_tcb_t *a = tt_task(0, "a", 4);
    tk_tcb_t *b = tt_task(1, "b", 4);
    tk_tcb_t *c = tt_task(2, "c", 9);
    TEST_ASSERT_EQUAL_HEX32((1u << 9) | (1u << 4) | 1u, tk_sched.ready_map);
    tk_ready_remove(c);
    TEST_ASSERT_EQUAL_HEX32((1u << 4) | 1u, tk_sched.ready_map);
    tk_ready_remove(a);
    TEST_ASSERT_EQUAL_HEX32((1u << 4) | 1u, tk_sched.ready_map); /* b still there */
    tk_ready_remove(b);
    TEST_ASSERT_EQUAL_HEX32(1u, tk_sched.ready_map);
    TEST_ASSERT_EQUAL_UINT32(0, tk_highest_ready()); /* idle */
}

static void test_create_rules(void)
{
    static tt_task_t extra;
    TT_EXPECT_ASSERT((void)tk_task_create(&extra.tcb, "bad", NULL, NULL, extra.stack,
                                          TT_STACK_WORDS, 32));
    tt_reset();
    TT_EXPECT_ASSERT((void)tk_task_create(&extra.tcb, "zero", NULL, NULL, extra.stack,
                                          TT_STACK_WORDS, 0));
    tt_reset();
    (void)tt_task(0, "a", 3);
    sim_start();
    TEST_ASSERT_EQUAL_INT(TK_ERR_STARTED, tk_task_create(&extra.tcb, "late", NULL, NULL,
                                                         extra.stack, TT_STACK_WORDS, 3));
}

static void test_idle_runs_when_nothing_else(void)
{
    tk_tcb_t *a = tt_task(0, "a", 3);
    sim_start();
    TT_AS(a);
    tk_delay(5);
    TEST_ASSERT_EQUAL_STRING("idle", tk_current->name);
    TEST_ASSERT_EQUAL_INT(TK_BLOCKED, a->state);
    TEST_ASSERT_TRUE(tk_tickless_ok());
}

/* T-HOST-02: three equals rotate every tick with a 1-tick slice. */
static void test_round_robin_rotation(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 5);
    tk_tcb_t *c = tt_task(2, "c", 5);
    sim_start();
    TEST_ASSERT_EQUAL_PTR(a, tk_current);
    const tk_tcb_t *order[6] = {b, c, a, b, c, a};
    for (int i = 0; i < 6; i++) {
        sim_tick(1);
        TEST_ASSERT_EQUAL_PTR(order[i], tk_current);
    }
    TEST_ASSERT_EQUAL_UINT32(6, sim_nlog);
}

static void test_no_rotation_when_alone(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    (void)tt_task(1, "low", 2);
    sim_start();
    for (int i = 0; i < 5; i++) {
        sim_tick(1);
        TEST_ASSERT_EQUAL_PTR(a, tk_current);
    }
    TEST_ASSERT_EQUAL_UINT32(0, sim_nlog);
}

static void test_yield_goes_to_tail(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 5);
    tk_tcb_t *c = tt_task(2, "c", 5);
    sim_start();
    TT_AS(a);
    tk_yield();
    TT_AS(b);
    tk_yield();
    TT_AS(c);
    tk_yield();
    TT_AS(a);
}

/* A task that blocks and wakes is appended after the equals already ready. */
static void test_fifo_on_reready(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 5);
    tk_tcb_t *c = tt_task(2, "c", 5);
    sim_start();
    TT_AS(a);
    tk_delay(1); /* a leaves; b runs */
    TT_AS(b);
    sim_tick(1); /* a wakes at the tail: c, a; b's slice also expires -> c */
    TT_AS(c);
    sim_tick(1);
    TT_AS(a);
    sim_tick(1);
    TT_AS(b);
}

static void test_higher_priority_preempts_on_resume(void)
{
    tk_tcb_t *lo = tt_task(0, "lo", 2);
    tk_tcb_t *hi = tt_task(1, "hi", 9);
    sim_start();
    TT_AS(hi);
    tk_suspend(hi);
    TT_AS(lo);
    tk_resume(hi); /* TK-SCH-03: before the readying call returns */
    TT_AS(hi);
    TEST_ASSERT_EQUAL_INT(TK_READY, lo->state);
}

static void test_equal_priority_does_not_preempt(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 5);
    sim_start();
    TT_AS(a);
    tk_suspend(b);
    tk_resume(b);
    TT_AS(a);
}

static void test_task_exit_marks_dead(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    sim_start();
    TT_AS(a);
    tk_task_retire(); /* tk_task_exit() without its final idle loop */
    TEST_ASSERT_EQUAL_INT(TK_DEAD, a->state);
    TEST_ASSERT_EQUAL_STRING("idle", tk_current->name);
    TEST_ASSERT_NOT_NULL(strstr(sim_out, "task a returned"));
}

static void test_trace_ids_and_guard_follow_switch(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 6);
    tk_set_trace_id(b, 6);
    sim_start();
    TEST_ASSERT_EQUAL_UINT8(6, sim_last_trace);
    TEST_ASSERT_EQUAL_PTR(b, sim_last_guard);
    tk_delay(1);
    TEST_ASSERT_EQUAL_UINT8(a->trace_id, sim_last_trace);
    TEST_ASSERT_EQUAL_PTR(a, sim_last_guard);
}

static void test_stats_dump_lists_tasks(void)
{
    (void)tt_task(0, "worker", 5);
    sim_start();
    tk_delay(2);
    sim_tick(2);
    tk_stats_dump(tk_port_putc);
    TEST_ASSERT_NOT_NULL(strstr(sim_out, "worker"));
    TEST_ASSERT_NOT_NULL(strstr(sim_out, "idle"));
    TEST_ASSERT_NOT_NULL(strstr(sim_out, "switch cycles"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_highest_ready_all_patterns);
    RUN_TEST(test_every_single_priority);
    RUN_TEST(test_insert_remove_keeps_map);
    RUN_TEST(test_create_rules);
    RUN_TEST(test_idle_runs_when_nothing_else);
    RUN_TEST(test_round_robin_rotation);
    RUN_TEST(test_no_rotation_when_alone);
    RUN_TEST(test_yield_goes_to_tail);
    RUN_TEST(test_fifo_on_reready);
    RUN_TEST(test_higher_priority_preempts_on_resume);
    RUN_TEST(test_equal_priority_does_not_preempt);
    RUN_TEST(test_task_exit_marks_dead);
    RUN_TEST(test_trace_ids_and_guard_follow_switch);
    RUN_TEST(test_stats_dump_lists_tasks);
    return UNITY_END();
}
