/*
 * test_evt.c - T-HOST-08: wait-any and wait-all, clear-on-exit applied after
 * every waiter is evaluated, the deferred ISR path and its full ring.
 * @verifies TK-EVT-01 TK-EVT-02 TK-EVT-03 TK-EVT-04 TK-EVT-05
 */
#include "tk_test_util.h"

static tk_evt_t e;

void setUp(void)
{
    tt_reset();
    tk_evt_init(&e);
}
void tearDown(void) {}

static void test_any_and_all(void)
{
    tk_tcb_t *any = tt_task(0, "any", 6);
    tk_tcb_t *all = tt_task(1, "all", 5);
    tk_tcb_t *set = tt_task(2, "set", 2);
    sim_start();
    TT_AS(any);
    TEST_ASSERT_EQUAL_INT(TK_PENDING, tk_evt_wait(&e, 0x3u, TK_EVT_ANY, TK_FOREVER, NULL));
    TT_AS(all);
    TEST_ASSERT_EQUAL_INT(TK_PENDING, tk_evt_wait(&e, 0x3u, TK_EVT_ALL, TK_FOREVER, NULL));
    TT_AS(set);
    (void)tk_evt_set(&e, 0x1u);
    TT_AS(any);
    TEST_ASSERT_EQUAL_HEX32(0x1u, any->evt_bits);
    TEST_ASSERT_EQUAL_INT(TK_BLOCKED, all->state);
    tk_suspend(any);
    TT_AS(set);
    (void)tk_evt_set(&e, 0x2u);
    TT_AS(all);
    TEST_ASSERT_EQUAL_HEX32(0x3u, all->evt_bits);
    TEST_ASSERT_EQUAL_HEX32(0x3u, tk_evt_get(&e)); /* no clear requested */
}

/* TK-EVT-03: two clear-on-exit waiters on the same bit both wake. */
static void test_clear_after_all_evaluated(void)
{
    tk_tcb_t *w1 = tt_task(0, "w1", 6);
    tk_tcb_t *w2 = tt_task(1, "w2", 5);
    tk_tcb_t *set = tt_task(2, "set", 2);
    sim_start();
    (void)tk_evt_wait(&e, 0x10u, TK_EVT_ANY | TK_EVT_CLEAR, TK_FOREVER, NULL);
    TT_AS(w2);
    (void)tk_evt_wait(&e, 0x10u, TK_EVT_ANY | TK_EVT_CLEAR, TK_FOREVER, NULL);
    TT_AS(set);
    (void)tk_evt_set(&e, 0x30u);
    TEST_ASSERT_EQUAL_INT(TK_READY, w2->state);
    TT_AS(w1);
    TEST_ASSERT_EQUAL_HEX32(0x30u, w1->evt_bits);
    TEST_ASSERT_EQUAL_HEX32(0x30u, w2->evt_bits);
    TEST_ASSERT_EQUAL_HEX32(0x20u, tk_evt_get(&e)); /* only the waited bit cleared */
}

static void test_immediate_and_timeout(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    sim_start();
    (void)tk_evt_set(&e, 0x5u);
    uint32_t got = 0;
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_evt_wait(&e, 0x4u, TK_EVT_ALL | TK_EVT_CLEAR, 0, &got));
    TEST_ASSERT_EQUAL_HEX32(0x5u, got);
    TEST_ASSERT_EQUAL_HEX32(0x1u, tk_evt_get(&e));
    TEST_ASSERT_EQUAL_INT(TK_TIMEOUT, tk_evt_wait(&e, 0x6u, TK_EVT_ALL, 0, &got));
    TEST_ASSERT_EQUAL_INT(TK_PENDING, tk_evt_wait(&e, 0x6u, TK_EVT_ALL, 2, NULL));
    sim_tick(2);
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_TIMEOUT, a->wait_result);
    (void)tk_evt_clear(&e, 0x1u);
    TEST_ASSERT_EQUAL_HEX32(0x0u, tk_evt_get(&e));
}

static void test_reserved_bits_rejected(void)
{
    (void)tt_task(0, "a", 5);
    sim_start();
    TEST_ASSERT_EQUAL_INT(TK_ERR_PARAM, tk_evt_set(&e, 0x01000000u));
    TEST_ASSERT_EQUAL_INT(TK_ERR_PARAM, tk_evt_wait(&e, 0x80000000u, TK_EVT_ANY, 0, NULL));
    TEST_ASSERT_EQUAL_INT(TK_ERR_PARAM, tk_evt_wait(&e, 0u, TK_EVT_ANY, 0, NULL));
}

/* TK-EVT-04: the ISR only posts; the service task (priority 31) applies it. */
static void test_deferred_set_from_isr(void)
{
    tk_evt_service_enable();
    tk_tcb_t *w = tt_task(0, "w", 6);
    (void)tt_task(1, "low", 2);
    sim_start();
    TEST_ASSERT_EQUAL_STRING("tk_svc", tk_current->name);
    tk_suspend(tk_current); /* park the service task as if blocked */
    TT_AS(w);
    (void)tk_evt_wait(&e, 0x8u, TK_EVT_ANY, TK_FOREVER, NULL);
    sim_isr_enter(true);
    bool woken = false;
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_evt_set_from_isr(&e, 0x8u, &woken));
    sim_isr_exit();
    TEST_ASSERT_EQUAL_INT(TK_BLOCKED, w->state); /* nothing walked in the ISR */
    TEST_ASSERT_EQUAL_HEX32(0x0u, tk_evt_get(&e));
    tk_evt_service_run_once(); /* what the service task does when it runs */
    TT_AS(w);
    TEST_ASSERT_EQUAL_HEX32(0x8u, w->evt_bits);
}

static void test_deferred_ring_full(void)
{
    tk_evt_service_enable();
    (void)tt_task(0, "a", 5);
    sim_start();
    sim_isr_enter(true);
    for (uint32_t i = 0; i < TK_EVT_DEFER_DEPTH; i++) {
        TEST_ASSERT_EQUAL_INT(TK_OK, tk_evt_set_from_isr(&e, 1u << i, NULL));
    }
    TEST_ASSERT_EQUAL_INT(TK_ERR_FULL, tk_evt_set_from_isr(&e, 0x100u, NULL)); /* TK-EVT-05 */
    sim_isr_exit();
    tk_evt_service_run_once();
    TEST_ASSERT_EQUAL_HEX32((1u << TK_EVT_DEFER_DEPTH) - 1u, tk_evt_get(&e));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_any_and_all);
    RUN_TEST(test_clear_after_all_evaluated);
    RUN_TEST(test_immediate_and_timeout);
    RUN_TEST(test_reserved_bits_rejected);
    RUN_TEST(test_deferred_set_from_isr);
    RUN_TEST(test_deferred_ring_full);
    return UNITY_END();
}
