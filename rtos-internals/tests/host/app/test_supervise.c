/*
 * test_supervise.c - T-HOST-17 (supervisor check-ins, maintenance window,
 * breadcrumb, IWDG sizing), T-HOST-19 (health decision table: every
 * criterion alone and in combination), T-HOST-20 (overrun and deadline
 * monitors) and T-HOST-23 (power policy: Stop or Sleep, vetoes, caps).
 * @verifies FW-WDG-01 FW-WDG-02 FW-WDG-03 FW-WDG-04 FW-WDG-06 FW-UPD-12 FW-HLT-02
 * @verifies FW-HLT-05 TA-REL-02 TA-REL-03 TA-REL-06 FW-PWR-01 FW-PWR-04 FW-PWR-08
 */
#include <string.h>

#include "supervise.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

/* ---- T-HOST-19 ---------------------------------------------------------- */

static health_snapshot_t good(void)
{
    health_snapshot_t s = {.elapsed_ms = 10000, .good_windows = 3, .heartbeat_seen = true,
                           .busoff_count = 0, .sensors_present = 3, .sensors_expected = 3,
                           .min_stack_margin_pct = 40, .fault_since_boot = false,
                           .ms_since_last_miss = UINT32_MAX};
    return s;
}

#define CASE(stmt, verdict, bits)                                                                  \
    do {                                                                                           \
        health_snapshot_t s_ = good();                                                             \
        stmt;                                                                                      \
        uint32_t w_ = 0;                                                                           \
        TEST_ASSERT_EQUAL(verdict, health_eval(&s_, &w_));                                         \
        TEST_ASSERT_EQUAL_HEX32(bits, w_);                                                         \
    } while (0)

static void test_health_table(void)
{
    CASE((void)0, HEALTH_PASS, 0); /* every criterion met */
    /* hard failures fail at once */
    CASE(s_.fault_since_boot = true, HEALTH_FAIL, HLT_FAULT);
    CASE(s_.busoff_count = 1, HEALTH_FAIL, HLT_BUSOFF);
    CASE(s_.min_stack_margin_pct = 9, HEALTH_FAIL, HLT_STACK);
    CASE(s_.min_stack_margin_pct = 10, HEALTH_PASS, 0);
    CASE(s_.sensors_present = 1, HEALTH_FAIL, HLT_SENSORS);
    CASE((s_.sensors_present = 1, s_.sensors_expected = 1), HEALTH_PASS, 0); /* absent before too */
    /* soft criteria wait for the window */
    CASE(s_.good_windows = 2, HEALTH_PENDING, HLT_CHECKIN);
    CASE(s_.heartbeat_seen = false, HEALTH_PENDING, HLT_HEARTBEAT);
    CASE(s_.ms_since_last_miss = 29999, HEALTH_PENDING, HLT_DEADLINE);
    CASE(s_.ms_since_last_miss = 30000, HEALTH_PASS, 0);
    CASE((s_.heartbeat_seen = false, s_.elapsed_ms = HEALTH_WINDOW_MS), HEALTH_FAIL,
         HLT_HEARTBEAT | HLT_TIMEOUT);
    /* combinations report every failing criterion */
    CASE((s_.fault_since_boot = true, s_.heartbeat_seen = false), HEALTH_FAIL,
         HLT_FAULT | HLT_HEARTBEAT);
    CASE((s_.good_windows = 0, s_.ms_since_last_miss = 0), HEALTH_PENDING,
         HLT_CHECKIN | HLT_DEADLINE);
}

/* ---- T-HOST-17 ---------------------------------------------------------- */

static void test_watchdog_checkins_and_breadcrumb(void)
{
    wdg_sup_t w;
    wdg_init(&w, 3, 0);
    wdg_configure(&w, 0, 750, false);
    wdg_configure(&w, 1, 300, false);
    wdg_configure(&w, 2, 1000, true);
    wdg_set_idle(&w, 2, true, 0); /* a sporadic task blocked on an empty queue */
    uint32_t now = 0;
    for (int k = 0; k < 8; k++) {
        now += 250;
        wdg_checkin(&w, 0, now);
        wdg_checkin(&w, 1, now);
        TEST_ASSERT_TRUE(wdg_evaluate(&w, now, false));
    }
    TEST_ASSERT_EQUAL_UINT8(8, w.good_windows);
    /* task 1 stops checking in */
    now += 250;
    wdg_checkin(&w, 0, now);
    TEST_ASSERT_TRUE(wdg_evaluate(&w, now, false)); /* 250 ms silent: within 300 */
    now += 250;
    wdg_checkin(&w, 0, now);
    TEST_ASSERT_FALSE(wdg_evaluate(&w, now, false));
    TEST_ASSERT_TRUE(w.starved);
    TEST_ASSERT_EQUAL_UINT8(1, w.crumb.task);
    TEST_ASSERT_EQUAL_UINT32(now - 500u, w.crumb.last_checkin);
    TEST_ASSERT_EQUAL_UINT32(now, w.crumb.now);
    wdg_checkin(&w, 1, now);
    TEST_ASSERT_FALSE(wdg_evaluate(&w, now + 250u, false)); /* latched */
}

static void test_watchdog_maintenance_and_trial(void)
{
    wdg_sup_t w;
    wdg_init(&w, 1, 0);
    wdg_configure(&w, 0, 300, false);
    wdg_maintenance(&w, 6000, 0); /* three sector erases with margin */
    TEST_ASSERT_TRUE(wdg_evaluate(&w, 2500, false));
    TEST_ASSERT_TRUE(wdg_evaluate(&w, 5999, false));
    TEST_ASSERT_TRUE(wdg_evaluate(&w, 6000, false)); /* window ends, windows restart */
    TEST_ASSERT_FALSE(wdg_evaluate(&w, 6300, false));
    wdg_init(&w, 1, 0);
    wdg_configure(&w, 0, 300, false);
    wdg_checkin(&w, 0, 100);
    TEST_ASSERT_FALSE(wdg_evaluate(&w, 200, true)); /* trial deadline passed: no kick */
    TEST_ASSERT_FALSE(w.starved);
}

/* FW-WDG-04 and the worked example of 6.20: prescaler 64, reload 4095. */
static void test_iwdg_sizing(void)
{
    TEST_ASSERT_EQUAL_UINT32(5577, iwdg_timeout_ms(64, 4095, 47000)); /* fastest LSI */
    TEST_ASSERT_EQUAL_UINT32(15420, iwdg_timeout_ms(64, 4095, 17000)); /* slowest LSI */
    TEST_ASSERT_TRUE(iwdg_timeout_ms(64, 4095, 47000) > 4000u);      /* covers a 2 s erase */
}

/* ---- T-HOST-20 (monitors) --------------------------------------------------- */

static void test_overrun_once_per_job(void)
{
    mon_task_t m = {.budget_cycles = 1000};
    mon_job_start(&m);
    TEST_ASSERT_FALSE(mon_switched_out(&m, 600));
    TEST_ASSERT_TRUE(mon_switched_out(&m, 600)); /* 1200 > 1000 */
    TEST_ASSERT_FALSE(mon_switched_out(&m, 600)); /* still the same job */
    TEST_ASSERT_EQUAL_UINT32(1, m.overruns);
    TEST_ASSERT_EQUAL(MON_OK, mon_job_end(&m, 100, 10, 108));
    TEST_ASSERT_EQUAL_UINT32(1800, m.max_job_cycles);
    mon_job_start(&m);
    TEST_ASSERT_FALSE(mon_switched_out(&m, 900));
}

static void test_deadline_miss_and_escalation(void)
{
    mon_task_t m = {.budget_cycles = 0};
    TEST_ASSERT_EQUAL(MON_MISS, mon_job_end(&m, 0, 10, 11));
    TEST_ASSERT_EQUAL(MON_MISS, mon_job_end(&m, 20, 10, 31));
    TEST_ASSERT_EQUAL(MON_ESCALATE, mon_job_end(&m, 40, 10, 51)); /* 3 in a row */
    TEST_ASSERT_EQUAL(MON_OK, mon_job_end(&m, 60, 10, 70));
    TEST_ASSERT_EQUAL(MON_MISS, mon_job_end(&m, 80, 10, 95));
    TEST_ASSERT_EQUAL_UINT32(4, m.misses);
    TEST_ASSERT_EQUAL_UINT32(15, m.max_resp_ms);
}

/* ---- T-HOST-23 ------------------------------------------------------------ */

static void test_power_policy(void)
{
    pwr_plan_t p = pwr_decide(500, 0, 30, 5577);
    TEST_ASSERT_EQUAL(PWR_STOP, p.mode);
    TEST_ASSERT_EQUAL_UINT32(500, p.ms);
    p = pwr_decide(20, 0, 30, 5577); /* shorter than the break-even threshold */
    TEST_ASSERT_EQUAL(PWR_SLEEP, p.mode);
    uint32_t vetoes[] = {PWR_VETO_UDS, PWR_VETO_ISOTP, PWR_VETO_DMA, PWR_VETO_CANTX, PWR_VETO_UART};
    for (unsigned i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL(PWR_SLEEP, pwr_decide(500, vetoes[i], 30, 5577).mode);
    }
    p = pwr_decide(60000, 0, 30, 5577); /* IWDG keeps counting in Stop: half its period */
    TEST_ASSERT_EQUAL_UINT32(2788, p.ms);
    p = pwr_decide(0xFFFFFFFFu, 0, 30, 200000);
    TEST_ASSERT_EQUAL_UINT32(PWR_RTC_MAX_MS, p.ms);
    TEST_ASSERT_EQUAL(PWR_NONE, pwr_decide(0, 0, 30, 5577).mode);
}

static void test_battery_estimate(void)
{
    /* datasheet typicals: 87 mA run, 59 mA sleep, 0.31 mA stop; 1 percent run,
     * 1 percent sleep, 98 percent stop; 2000 mAh -> 2000000 / 1764 = 1133 h */
    TEST_ASSERT_EQUAL_UINT32(1133, pwr_battery_hours(2000, 87000, 59000, 310, 10, 10, 980));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_health_table);
    RUN_TEST(test_watchdog_checkins_and_breadcrumb);
    RUN_TEST(test_watchdog_maintenance_and_trial);
    RUN_TEST(test_iwdg_sizing);
    RUN_TEST(test_overrun_once_per_job);
    RUN_TEST(test_deadline_miss_and_escalation);
    RUN_TEST(test_power_policy);
    RUN_TEST(test_battery_estimate);
    return UNITY_END();
}
