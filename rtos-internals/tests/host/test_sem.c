/*
 * test_sem.c - T-HOST-04: counting, timeouts, give-to-waiter hand-off, wake
 * order, and a give racing with a timeout.
 * @verifies TK-SEM-01 TK-SEM-02 TK-SEM-03 TK-ISR-04 TK-ISR-05
 */
#include "tk_test_util.h"

static tk_sem_t s;

void setUp(void) { tt_reset(); }
void tearDown(void) {}

static void test_counting(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_sem_init(&s, 2, 3);
    sim_start();
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_sem_take(&s, TK_NO_WAIT));
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_sem_take(&s, TK_NO_WAIT));
    TEST_ASSERT_EQUAL_INT(TK_TIMEOUT, tk_sem_take(&s, TK_NO_WAIT)); /* never blocks */
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_sem_give(&s));
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_sem_give(&s));
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_sem_give(&s));
    TEST_ASSERT_EQUAL_INT(TK_ERR_FULL, tk_sem_give(&s));
    TEST_ASSERT_EQUAL_INT32(3, s.count);
}

static void test_timeout(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_sem_init(&s, 0, 1);
    sim_start();
    TEST_ASSERT_EQUAL_INT(TK_PENDING, tk_sem_take(&s, 5));
    TEST_ASSERT_EQUAL_INT(TK_BLOCKED, a->state);
    sim_tick(4);
    TEST_ASSERT_EQUAL_INT(TK_BLOCKED, a->state);
    sim_tick(1);
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_TIMEOUT, a->wait_result);
    TEST_ASSERT_TRUE(tk_list_empty(&s.waiters));
}

static void test_forever_never_times_out(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 3);
    tk_sem_init(&s, 0, 1);
    sim_start();
    (void)tk_sem_take(&s, TK_FOREVER);
    sim_tick(100000);
    TT_AS(b);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_sem_give(&s)); /* hand-off preempts b */
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_OK, a->wait_result);
    TEST_ASSERT_EQUAL_INT32(0, s.count); /* the token went to a, not the count */
}

/* Wake order: highest priority first, FIFO among equals (TK-SEM-02). */
static void test_wake_order(void)
{
    tk_tcb_t *h1 = tt_task(0, "h1", 8);
    tk_tcb_t *m = tt_task(1, "m", 6);
    tk_tcb_t *h2 = tt_task(2, "h2", 8);
    tk_tcb_t *g = tt_task(3, "giver", 2);
    tk_sem_init(&s, 0, 10);
    sim_start();
    TT_AS(h1);
    (void)tk_sem_take(&s, TK_FOREVER);
    TT_AS(h2);
    (void)tk_sem_take(&s, TK_FOREVER);
    TT_AS(m);
    (void)tk_sem_take(&s, TK_FOREVER);
    TT_AS(g);
    const tk_tcb_t *order[3] = {h1, h2, m};
    for (int i = 0; i < 3; i++) {
        TT_AS(g);
        TEST_ASSERT_EQUAL_INT(TK_OK, tk_sem_give(&s));
        TEST_ASSERT_EQUAL_PTR(order[i], tk_current);
        tk_suspend(tk_current);
    }
}

/* TK-SEM-03: a give on the tick where the waiter would time out is never
 * lost: either the waiter gets the token, or the count keeps it. */
static void test_give_races_timeout(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 3);
    tk_sem_init(&s, 0, 4);
    sim_start();
    (void)tk_sem_take(&s, 3);
    sim_tick(2);
    TT_AS(b);
    /* give first, then the tick that would have timed a out */
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_sem_give(&s));
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_OK, a->wait_result);
    sim_tick(1);
    TEST_ASSERT_EQUAL_INT32(0, s.count);

    /* now the other order: the timeout wins, the give lands in the count */
    (void)tk_sem_take(&s, 2);
    sim_tick(2);
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_TIMEOUT, a->wait_result);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_sem_give(&s));
    TEST_ASSERT_EQUAL_INT32(1, s.count);
}

static void test_give_from_isr_reports_woken(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 3);
    tk_sem_init(&s, 0, 1);
    sim_start();
    (void)tk_sem_take(&s, TK_FOREVER);
    TT_AS(b);
    bool woken = false;
    sim_isr_enter(true);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_sem_give_from_isr(&s, &woken));
    TEST_ASSERT_TRUE(woken);
    tk_yield_from_isr(woken);
    TT_AS(b); /* not yet: the switch happens at ISR exit (TK-ISR-06) */
    sim_isr_exit();
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_OK, a->wait_result);
}

static void test_isr_misuse_asserts(void)
{
    (void)tt_task(0, "a", 5);
    tk_sem_init(&s, 1, 1);
    sim_start();
    bool woken = false;
    sim_isr_enter(false); /* an ISR above the kernel band */
    TT_EXPECT_ASSERT((void)tk_sem_give_from_isr(&s, &woken));
    sim_isr_exit();
    sim_isr_enter(true);
    TT_EXPECT_ASSERT((void)tk_sem_take(&s, 1)); /* blocking call from an ISR */
    sim_isr_exit();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_counting);
    RUN_TEST(test_timeout);
    RUN_TEST(test_forever_never_times_out);
    RUN_TEST(test_wake_order);
    RUN_TEST(test_give_races_timeout);
    RUN_TEST(test_give_from_isr_reports_woken);
    RUN_TEST(test_isr_misuse_asserts);
    return UNITY_END();
}
