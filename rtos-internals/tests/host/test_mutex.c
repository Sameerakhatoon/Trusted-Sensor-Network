/*
 * test_mutex.c - T-HOST-05 (ownership, recursion, simple inheritance) and
 * T-HOST-06 (transitive inheritance up to depth 8, cycles, recompute on
 * unlock and on waiter timeout).
 * @verifies TK-MTX-01 TK-MTX-02 TK-MTX-03 TK-MTX-04 TK-MTX-05 TK-MTX-06
 */
#include "tk_test_util.h"

static tk_mutex_t m1, m2, mx[10];

void setUp(void) { tt_reset(); }
void tearDown(void) {}

static void test_ownership_and_recursion(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 4);
    tk_mutex_init(&m1, true);
    sim_start();
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_lock(&m1, TK_NO_WAIT));
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_lock(&m1, TK_NO_WAIT));
    TEST_ASSERT_EQUAL_UINT16(2, m1.recursion);
    TEST_ASSERT_EQUAL_PTR(&m1, a->held);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_unlock(&m1));
    TEST_ASSERT_EQUAL_PTR(a, m1.owner);
    tk_suspend(a);
    TT_AS(b);
    TEST_ASSERT_EQUAL_INT(TK_ERR_NOT_OWNER, tk_mutex_unlock(&m1));
    TEST_ASSERT_EQUAL_INT(TK_TIMEOUT, tk_mutex_lock(&m1, TK_NO_WAIT));
    tk_resume(a);
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_unlock(&m1));
    TEST_ASSERT_NULL(m1.owner);
    TEST_ASSERT_NULL(a->held);
}

/* L holds the lock, H blocks: L runs at H's priority until it unlocks, so M
 * cannot preempt it (TK-MTX-02), then drops back (TK-MTX-04). */
static void test_simple_inheritance(void)
{
    tk_tcb_t *h = tt_task(0, "H", 9);
    tk_tcb_t *m = tt_task(1, "M", 6);
    tk_tcb_t *l = tt_task(2, "L", 3);
    tk_mutex_init(&m1, true);
    sim_start();
    tk_suspend(h);
    TT_AS(m);
    tk_suspend(m);
    TT_AS(l);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_lock(&m1, TK_FOREVER));
    tk_resume(h);
    TT_AS(h);
    TEST_ASSERT_EQUAL_INT(TK_PENDING, tk_mutex_lock(&m1, TK_FOREVER));
    TT_AS(l);
    TEST_ASSERT_EQUAL_UINT8(9, l->eff_prio);
    TEST_ASSERT_EQUAL_UINT8(3, l->base_prio);
    tk_resume(m); /* M is ready but must not preempt the inheriting L */
    TT_AS(l);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_unlock(&m1));
    TT_AS(h); /* hand-off: H owns the mutex and runs */
    TEST_ASSERT_EQUAL_PTR(h, m1.owner);
    TEST_ASSERT_EQUAL_INT(TK_OK, h->wait_result);
    TEST_ASSERT_EQUAL_UINT8(3, l->eff_prio);
}

/* Without inheritance M runs while H waits: the unbounded inversion. */
static void test_no_inheritance_shows_inversion(void)
{
    tk_tcb_t *h = tt_task(0, "H", 9);
    tk_tcb_t *m = tt_task(1, "M", 6);
    tk_tcb_t *l = tt_task(2, "L", 3);
    tk_mutex_init(&m1, false);
    sim_start();
    tk_suspend(h);
    tk_suspend(m);
    TT_AS(l);
    (void)tk_mutex_lock(&m1, TK_FOREVER);
    tk_resume(h);
    (void)tk_mutex_lock(&m1, TK_FOREVER);
    TT_AS(l);
    TEST_ASSERT_EQUAL_UINT8(3, l->eff_prio);
    tk_resume(m);
    TT_AS(m); /* M preempts L: H waits for M too */
}

/* TK-MTX-03: H -> m2 (owned by M1) -> m1 (owned by L). L inherits 9. */
static void test_transitive_chain(void)
{
    tk_tcb_t *h = tt_task(0, "H", 9);
    tk_tcb_t *m = tt_task(1, "M1", 6);
    tk_tcb_t *l = tt_task(2, "L", 3);
    tk_mutex_init(&m1, true);
    tk_mutex_init(&m2, true);
    sim_start();
    tk_suspend(h);
    tk_suspend(m);
    TT_AS(l);
    (void)tk_mutex_lock(&m1, TK_FOREVER);
    tk_resume(m);
    TT_AS(m);
    (void)tk_mutex_lock(&m2, TK_FOREVER);
    (void)tk_mutex_lock(&m1, TK_FOREVER); /* M1 blocks, L inherits 6 */
    TT_AS(l);
    TEST_ASSERT_EQUAL_UINT8(6, l->eff_prio);
    tk_resume(h);
    TT_AS(h);
    (void)tk_mutex_lock(&m2, TK_FOREVER); /* H blocks: M1 -> 9, L -> 9 */
    TEST_ASSERT_EQUAL_UINT8(9, m->eff_prio);
    TEST_ASSERT_EQUAL_UINT8(9, l->eff_prio);
    TT_AS(l);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_unlock(&m1)); /* M1 gets m1 and runs at 9 */
    TT_AS(m);
    TEST_ASSERT_EQUAL_UINT8(3, l->eff_prio);
    TEST_ASSERT_EQUAL_UINT8(9, m->eff_prio); /* still holds m2 that H wants */
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_unlock(&m1));
    TEST_ASSERT_EQUAL_UINT8(9, m->eff_prio);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_unlock(&m2));
    TT_AS(h);
    TEST_ASSERT_EQUAL_UINT8(6, m->eff_prio);
}

/* TK-MTX-04: releasing one of two mutexes keeps the inheritance owed by the
 * other (the FreeRTOS shortcut would keep the raised priority until both are
 * released; tk recomputes exactly). */
static void test_recompute_with_two_held(void)
{
    tk_tcb_t *h = tt_task(0, "H", 9);
    tk_tcb_t *m = tt_task(1, "M", 6);
    tk_tcb_t *l = tt_task(2, "L", 3);
    tk_mutex_init(&m1, true);
    tk_mutex_init(&m2, true);
    sim_start();
    tk_suspend(h);
    tk_suspend(m);
    TT_AS(l);
    (void)tk_mutex_lock(&m1, TK_FOREVER);
    (void)tk_mutex_lock(&m2, TK_FOREVER);
    tk_resume(m);
    (void)tk_mutex_lock(&m1, TK_FOREVER); /* M waits on m1 */
    tk_resume(h);
    (void)tk_mutex_lock(&m2, TK_FOREVER); /* H waits on m2 */
    TT_AS(l);
    TEST_ASSERT_EQUAL_UINT8(9, l->eff_prio);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_unlock(&m2));
    TT_AS(h);
    TEST_ASSERT_EQUAL_UINT8(6, l->eff_prio); /* still owes M via m1 */
    tk_suspend(h);
    TT_AS(l);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_mutex_unlock(&m1));
    TT_AS(m);
    TEST_ASSERT_EQUAL_UINT8(3, l->eff_prio);
}

/* TK-MTX-05: the high waiter times out, the owner drops at once. */
static void test_waiter_timeout_disinherits(void)
{
    tk_tcb_t *h = tt_task(0, "H", 9);
    tk_tcb_t *l = tt_task(1, "L", 3);
    tk_mutex_init(&m1, true);
    sim_start();
    tk_suspend(h);
    TT_AS(l);
    (void)tk_mutex_lock(&m1, TK_FOREVER);
    tk_resume(h);
    (void)tk_mutex_lock(&m1, 4);
    TEST_ASSERT_EQUAL_UINT8(9, l->eff_prio);
    sim_tick(4);
    TT_AS(h);
    TEST_ASSERT_EQUAL_INT(TK_TIMEOUT, h->wait_result);
    TEST_ASSERT_EQUAL_UINT8(3, l->eff_prio);
    TEST_ASSERT_TRUE(tk_list_empty(&m1.waiters));
}

/* A cycle is refused instead of blocking forever. */
static void test_cycle_is_deadlock(void)
{
    tk_tcb_t *a = tt_task(0, "A", 5);
    tk_tcb_t *b = tt_task(1, "B", 4);
    tk_mutex_init(&m1, true);
    tk_mutex_init(&m2, true);
    sim_start();
    TT_AS(a);
    (void)tk_mutex_lock(&m1, TK_FOREVER);
    tk_suspend(a);
    TT_AS(b);
    (void)tk_mutex_lock(&m2, TK_FOREVER);
    tk_resume(a);
    TT_AS(a);
    (void)tk_mutex_lock(&m2, TK_FOREVER); /* A waits for B */
    TT_AS(b);
    TEST_ASSERT_EQUAL_INT(TK_ERR_DEADLOCK, tk_mutex_lock(&m1, TK_FOREVER));
    TEST_ASSERT_EQUAL_INT(TK_RUNNING, b->state);
}

/* A chain of 8 owners is followed; the 9th link is refused. Task i holds
 * mx[i] and waits for mx[i-1]; task 0 holds mx[0]. */
static void test_depth_limit(void)
{
    tk_tcb_t *t[10];
    static const char *const names[10] = {"t0", "t1", "t2", "t3", "t4",
                                          "t5", "t6", "t7", "t8", "t9"};
    for (int i = 0; i < 10; i++) {
        tk_mutex_init(&mx[i], true);
        t[i] = tt_task(i, names[i], (uint8_t)(2 + i));
    }
    sim_start();
    for (int i = 9; i >= 0; i--) {
        TT_AS(t[i]);
        tk_suspend(t[i]);
    }
    for (int i = 0; i < 10; i++) {
        tk_resume(t[i]);
        TT_AS(t[i]);
        (void)tk_mutex_lock(&mx[i], TK_FOREVER);
        if (i == 0) {
            continue;
        }
        int rc = tk_mutex_lock(&mx[i - 1], TK_FOREVER);
        if (i <= 8) {
            TEST_ASSERT_EQUAL_INT(TK_PENDING, rc);
            TEST_ASSERT_EQUAL_UINT8(2 + i, t[0]->eff_prio); /* inherited along the chain */
        } else {
            TEST_ASSERT_EQUAL_INT(TK_ERR_DEADLOCK, rc); /* 9 owners deep */
        }
    }
}

static void test_mutex_from_isr_asserts(void)
{
    (void)tt_task(0, "a", 5);
    tk_mutex_init(&m1, true);
    sim_start();
    sim_isr_enter(true);
    TT_EXPECT_ASSERT((void)tk_mutex_lock(&m1, TK_NO_WAIT));
    TT_EXPECT_ASSERT((void)tk_mutex_unlock(&m1));
    sim_isr_exit();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ownership_and_recursion);
    RUN_TEST(test_simple_inheritance);
    RUN_TEST(test_no_inheritance_shows_inversion);
    RUN_TEST(test_transitive_chain);
    RUN_TEST(test_recompute_with_two_held);
    RUN_TEST(test_waiter_timeout_disinherits);
    RUN_TEST(test_cycle_is_deadlock);
    RUN_TEST(test_depth_limit);
    RUN_TEST(test_mutex_from_isr_asserts);
    return UNITY_END();
}
