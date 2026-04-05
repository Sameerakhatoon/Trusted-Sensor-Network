/*
 * test_time.c - T-HOST-03 (delay list across the tick wrap, drift-free
 * periodic release) and T-HOST-09 (tickless next-wake computation, the
 * 24-bit SysTick cap and the tick correction arithmetic).
 * @verifies TK-TIM-02 TK-TIM-03 TK-TIM-04
 */
#include <string.h>

#include "tk_test_util.h"
#include "tk_tickless_math.h"

void setUp(void) { tt_reset(); }
void tearDown(void) {}

static void test_delay_releases_on_nth_tick(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    sim_start();
    tk_delay(3);
    TEST_ASSERT_EQUAL_INT(TK_BLOCKED, a->state);
    sim_tick(1);
    sim_tick(1);
    TEST_ASSERT_EQUAL_INT(TK_BLOCKED, a->state);
    sim_tick(1);
    TT_AS(a);
    TEST_ASSERT_EQUAL_INT(TK_OK, a->wait_result);
    TEST_ASSERT_EQUAL_UINT32(3, tk_now());
}

static void test_delay_zero_is_a_yield(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    tk_tcb_t *b = tt_task(1, "b", 5);
    sim_start();
    TT_AS(a);
    tk_delay(0);
    TT_AS(b);
}

/* Wake order is by wake time even when the 32-bit counter wraps between
 * the deadlines (TK-TIM-03). */
static void test_order_across_wrap(void)
{
    tk_tcb_t *a = tt_task(0, "a", 7);
    tk_tcb_t *b = tt_task(1, "b", 6);
    tk_tcb_t *c = tt_task(2, "c", 5);
    tk_sched.tick = 0xFFFFFFF0u;
    sim_start();
    TT_AS(a);
    tk_delay(30); /* wakes at 0x0000000E, after the wrap */
    TT_AS(b);
    tk_delay(5); /* wakes at 0xFFFFFFF5, before the wrap */
    TT_AS(c);
    tk_delay(20); /* wakes at 0x00000004 */
    TEST_ASSERT_EQUAL_STRING("idle", tk_current->name);

    const tk_tcb_t *expect[3] = {b, c, a};
    const uint32_t when[3] = {0xFFFFFFF5u, 0x00000004u, 0x0000000Eu};
    for (int i = 0; i < 3; i++) {
        while (tk_now() != when[i]) {
            TEST_ASSERT_EQUAL_STRING("idle", tk_current->name);
            sim_tick(1);
        }
        TEST_ASSERT_EQUAL_PTR(expect[i], tk_current);
        tk_suspend(tk_current);
    }
}

/* tk_delay_until releases at last + k * period even when the task runs late
 * inside a period: no cumulative drift (TK-TIM-02). */
static void test_delay_until_is_drift_free(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    sim_start();
    uint32_t last = tk_now();
    for (uint32_t k = 1; k <= 20; k++) {
        TT_AS(a);
        /* the job "takes" k % 4 ticks: advance time while a keeps running */
        for (uint32_t j = 0; j < k % 4u; j++) {
            sim_tick(1);
        }
        tk_delay_until(&last, 10);
        while (tk_current != a) {
            sim_tick(1);
        }
        TEST_ASSERT_EQUAL_UINT32(10u * k, tk_now());
    }
}

static void test_delay_until_overrun_does_not_block(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    sim_start();
    uint32_t last = tk_now();
    for (int j = 0; j < 15; j++) {
        sim_tick(1); /* the job overran its 10-tick period */
    }
    tk_delay_until(&last, 10);
    TT_AS(a); /* release time already passed: returns at once */
    TEST_ASSERT_EQUAL_UINT32(10, last);
}

/* ---- T-HOST-09: tickless ---------------------------------------------------- */

static void test_next_wake(void)
{
    (void)tt_task(0, "a", 5);
    (void)tt_task(1, "b", 4);
    sim_start();
    TEST_ASSERT_EQUAL_UINT32(TK_FOREVER, tk_ticks_to_next_wake());
    tk_delay(40);
    TEST_ASSERT_EQUAL_UINT32(40, tk_ticks_to_next_wake());
    tk_delay(25);
    TEST_ASSERT_EQUAL_UINT32(25, tk_ticks_to_next_wake());
    TEST_ASSERT_TRUE(tk_tickless_ok());
    sim_tick(10);
    TEST_ASSERT_EQUAL_UINT32(15, tk_ticks_to_next_wake());
}

static void test_tickless_sleep_announces_bulk(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    sim_start();
    tk_delay(50);
    uint32_t n = tk_ticks_to_next_wake();
    tk_port_tickless_sleep(n);
    TEST_ASSERT_EQUAL_UINT32(50, sim_last_sleep);
    TT_AS(a);
    TEST_ASSERT_EQUAL_UINT32(50, tk_now());
}

/* 168 MHz core clock, 1 kHz tick: one tick is 168000 cycles and the 24-bit
 * reload holds 99 whole ticks (2^24 / 168000 = 99.86) after the partial tick
 * that is already running, so at most 100 boundaries per sleep. */
static void test_cap_by_24bit_reload(void)
{
    tk_tl_plan_t p = tk_tl_plan(1000u, 100000u, 168000u);
    TEST_ASSERT_EQUAL_UINT32(100u, p.ticks);
    TEST_ASSERT_TRUE(p.reload <= 0x00FFFFFFu);
    TEST_ASSERT_EQUAL_UINT32(100000u + 99u * 168000u, p.reload);

    p = tk_tl_plan(5u, 1000u, 168000u);
    TEST_ASSERT_EQUAL_UINT32(5u, p.ticks);
    TEST_ASSERT_EQUAL_UINT32(1000u + 4u * 168000u, p.reload);

    /* 25 MHz (QEMU mps2): 2^24 / 25000 = 671 ticks */
    p = tk_tl_plan(TK_FOREVER, 25000u, 25000u);
    TEST_ASSERT_EQUAL_UINT32(671u, p.ticks);
}

/* Woken early by another interrupt: count whole ticks and find the partial
 * tick left until the next boundary. */
static void test_correction_after_early_wake(void)
{
    /* plan: 10 ticks of 1000 cycles, the current tick had 400 cycles left */
    tk_tl_plan_t p = tk_tl_plan(10u, 400u, 1000u);
    TEST_ASSERT_EQUAL_UINT32(400u + 9u * 1000u, p.reload);

    /* woke with 3500 cycles still to count: 5900 cycles elapsed */
    tk_tl_wake_t w = tk_tl_elapsed(p.reload, 3500u, 400u, 1000u);
    TEST_ASSERT_EQUAL_UINT32(6u, w.ticks);      /* 400, then 5 full ticks of 1000 */
    TEST_ASSERT_EQUAL_UINT32(500u, w.to_next);  /* 5900 - 400 - 5000 = 500 into tick 7 */

    /* woke before the first boundary */
    w = tk_tl_elapsed(p.reload, p.reload - 100u, 400u, 1000u);
    TEST_ASSERT_EQUAL_UINT32(0u, w.ticks);
    TEST_ASSERT_EQUAL_UINT32(300u, w.to_next);

    /* woke exactly on a boundary */
    w = tk_tl_elapsed(p.reload, p.reload - 1400u, 400u, 1000u);
    TEST_ASSERT_EQUAL_UINT32(2u, w.ticks);
    TEST_ASSERT_EQUAL_UINT32(1000u, w.to_next);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_delay_releases_on_nth_tick);
    RUN_TEST(test_delay_zero_is_a_yield);
    RUN_TEST(test_order_across_wrap);
    RUN_TEST(test_delay_until_is_drift_free);
    RUN_TEST(test_delay_until_overrun_does_not_block);
    RUN_TEST(test_next_wake);
    RUN_TEST(test_tickless_sleep_announces_bulk);
    RUN_TEST(test_cap_by_24bit_reload);
    RUN_TEST(test_correction_after_early_wake);
    return UNITY_END();
}
