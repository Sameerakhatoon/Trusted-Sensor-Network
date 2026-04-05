/*
 * test_queue.c - T-HOST-07: FIFO, send-front, blocking when full and empty,
 * direct copy to a waiting receiver, priority wake order, ISR variants.
 * @verifies TK-MQ-01 TK-MQ-02 TK-MQ-03 TK-MQ-04 TK-MQ-05
 */
#include "tk_test_util.h"

typedef struct {
    uint32_t a;
    uint16_t b;
    uint8_t c;
} item_t;

static tk_queue_t q;
static item_t storage[3];

void setUp(void)
{
    tt_reset();
    tk_queue_init(&q, storage, sizeof(item_t), 3);
}
void tearDown(void) {}

static item_t mk(uint32_t a) { return (item_t){a, (uint16_t)(a * 2u), (uint8_t)a}; }

static void test_fifo_and_front(void)
{
    (void)tt_task(0, "a", 5);
    sim_start();
    item_t x = mk(1), y = mk(2), z = mk(3), out;
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_send(&q, &x, TK_NO_WAIT));
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_send(&q, &y, TK_NO_WAIT));
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_send_front(&q, &z, TK_NO_WAIT));
    TEST_ASSERT_EQUAL_INT(TK_ERR_FULL, tk_queue_send(&q, &x, TK_NO_WAIT));
    TEST_ASSERT_EQUAL_UINT16(3, tk_queue_count(&q));
    const uint32_t expect[3] = {3, 1, 2};
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_recv(&q, &out, TK_NO_WAIT));
        TEST_ASSERT_EQUAL_UINT32(expect[i], out.a);
        TEST_ASSERT_EQUAL_UINT16(expect[i] * 2u, out.b);
    }
    TEST_ASSERT_EQUAL_INT(TK_ERR_EMPTY, tk_queue_recv(&q, &out, TK_NO_WAIT));
}

static void test_ring_wraps(void)
{
    (void)tt_task(0, "a", 5);
    sim_start();
    item_t out;
    for (uint32_t i = 0; i < 20; i++) {
        item_t v = mk(i);
        TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_send(&q, &v, TK_NO_WAIT));
        if (i % 2u == 1u) {
            TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_recv(&q, &out, TK_NO_WAIT));
            TEST_ASSERT_EQUAL_UINT32(i - 1u, out.a);
            TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_recv(&q, &out, TK_NO_WAIT));
            TEST_ASSERT_EQUAL_UINT32(i, out.a);
        }
    }
}

/* A sender finding a receiver waiting copies into its buffer directly. */
static void test_direct_copy_to_receiver(void)
{
    tk_tcb_t *r = tt_task(0, "rx", 6);
    tk_tcb_t *s = tt_task(1, "tx", 3);
    sim_start();
    static item_t got;
    TEST_ASSERT_EQUAL_INT(TK_PENDING, tk_queue_recv(&q, &got, TK_FOREVER));
    TT_AS(s);
    item_t v = mk(42);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_send(&q, &v, TK_FOREVER));
    TT_AS(r);
    TEST_ASSERT_EQUAL_UINT32(42, got.a);
    TEST_ASSERT_EQUAL_UINT16(0, tk_queue_count(&q)); /* the ring was skipped */
}

/* A sender blocked on a full queue is completed by the receiver. */
static void test_blocked_sender_completed_by_recv(void)
{
    tk_tcb_t *s = tt_task(0, "tx", 6);
    tk_tcb_t *r = tt_task(1, "rx", 3);
    sim_start();
    item_t v[4] = {mk(1), mk(2), mk(3), mk(4)}, out;
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_send(&q, &v[i], TK_FOREVER));
    }
    TEST_ASSERT_EQUAL_INT(TK_PENDING, tk_queue_send(&q, &v[3], TK_FOREVER));
    TT_AS(r);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_recv(&q, &out, TK_FOREVER));
    TT_AS(s); /* woken with its item already in the ring */
    TEST_ASSERT_EQUAL_INT(TK_OK, s->wait_result);
    TEST_ASSERT_EQUAL_UINT16(3, tk_queue_count(&q));
    tk_suspend(s);
    for (uint32_t i = 2; i <= 4; i++) {
        TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_recv(&q, &out, TK_NO_WAIT));
        TEST_ASSERT_EQUAL_UINT32(i, out.a);
    }
}

static void test_receivers_woken_by_priority(void)
{
    tk_tcb_t *lo = tt_task(0, "lo", 4);
    tk_tcb_t *hi = tt_task(1, "hi", 7);
    tk_tcb_t *tx = tt_task(2, "tx", 2);
    sim_start();
    static item_t got_hi, got_lo;
    TT_AS(hi);
    (void)tk_queue_recv(&q, &got_hi, TK_FOREVER);
    TT_AS(lo);
    (void)tk_queue_recv(&q, &got_lo, TK_FOREVER);
    TT_AS(tx);
    item_t v = mk(7);
    (void)tk_queue_send(&q, &v, TK_FOREVER);
    TT_AS(hi);
    TEST_ASSERT_EQUAL_UINT32(7, got_hi.a);
    TEST_ASSERT_EQUAL_INT(TK_BLOCKED, lo->state);
}

static void test_timeouts(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    sim_start();
    item_t out;
    TEST_ASSERT_EQUAL_INT(TK_PENDING, tk_queue_recv(&q, &out, 3));
    sim_tick(3);
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_TIMEOUT, a->wait_result);
    TEST_ASSERT_TRUE(tk_list_empty(&q.receivers));
}

static void test_isr_variants_never_block(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 3);
    sim_start();
    item_t out, v = mk(9);
    (void)tk_queue_recv(&q, &out, TK_FOREVER);
    TT_AS(b);
    bool woken = false;
    sim_isr_enter(true);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_send_from_isr(&q, &v, &woken));
    TEST_ASSERT_TRUE(woken);
    tk_yield_from_isr(woken);
    sim_isr_exit();
    TT_AS(a);
    tk_suspend(a);
    sim_isr_enter(true);
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_send_from_isr(&q, &v, NULL));
    }
    TEST_ASSERT_EQUAL_INT(TK_ERR_FULL, tk_queue_send_from_isr(&q, &v, NULL));
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_recv_from_isr(&q, &out, NULL));
    }
    TEST_ASSERT_EQUAL_INT(TK_ERR_EMPTY, tk_queue_recv_from_isr(&q, &out, NULL));
    sim_isr_exit();
}

static void test_item_size_limit(void)
{
    static uint8_t big[64];
    TT_EXPECT_ASSERT(tk_queue_init(&q, big, TK_QUEUE_MAX_ITEM + 1u, 1));
}

/* Front-blocked sender, send timeout, an ISR receive that completes a
 * blocked sender, and receive-side ring wrap with send_front. */
static void test_more_blocking_paths(void)
{
    tk_tcb_t *s = tt_task(0, "tx", 6);
    tk_tcb_t *r = tt_task(1, "rx", 3);
    sim_start();
    item_t v[5] = {mk(1), mk(2), mk(3), mk(4), mk(5)}, out;
    for (int i = 0; i < 3; i++) {
        (void)tk_queue_send(&q, &v[i], TK_NO_WAIT);
    }
    TEST_ASSERT_EQUAL_INT(TK_ERR_FULL, tk_queue_send_front(&q, &v[3], TK_NO_WAIT));
    TEST_ASSERT_EQUAL_INT(TK_PENDING, tk_queue_send_front(&q, &v[3], TK_FOREVER));
    TT_AS(r);
    bool woken = false;
    sim_isr_enter(true);
    TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_recv_from_isr(&q, &out, &woken));
    TEST_ASSERT_TRUE(woken);
    tk_yield_from_isr(woken);
    sim_isr_exit();
    TT_AS(s);
    TEST_ASSERT_EQUAL_UINT32(1, out.a);
    TEST_ASSERT_EQUAL_INT(TK_PENDING, tk_queue_send(&q, &v[4], 2)); /* full again: wait */
    sim_tick(2);
    TT_AS(s);
    TEST_ASSERT_EQUAL_INT(TK_TIMEOUT, s->wait_result);
    TEST_ASSERT_TRUE(tk_list_empty(&q.senders));
    const uint32_t want[3] = {4, 2, 3}; /* the front-sent item comes first */
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_INT(TK_OK, tk_queue_recv(&q, &out, TK_NO_WAIT));
        TEST_ASSERT_EQUAL_UINT32(want[i], out.a);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_more_blocking_paths);
    RUN_TEST(test_fifo_and_front);
    RUN_TEST(test_ring_wraps);
    RUN_TEST(test_direct_copy_to_receiver);
    RUN_TEST(test_blocked_sender_completed_by_recv);
    RUN_TEST(test_receivers_woken_by_priority);
    RUN_TEST(test_timeouts);
    RUN_TEST(test_isr_variants_never_block);
    RUN_TEST(test_item_size_limit);
    return UNITY_END();
}
