/*
 * test_stats.c - measurement hooks and the console formatter (6.10):
 * per-job cycle accounting, switch-time statistics from the port's stamps,
 * and every conversion tk_print supports.
 * @verifies TK-MEAS-01 TK-MEAS-02 TK-MEAS-04
 */
#include "tk_test_util.h"

extern volatile uint32_t tk_sw_stamp[2];

void setUp(void) { tt_reset(); }
void tearDown(void) {}

static char buf[256];
static unsigned nb;
static void put(char c)
{
    if (nb + 1u < sizeof buf) {
        buf[nb++] = c;
        buf[nb] = '\0';
    }
}

static void test_print_formats(void)
{
    nb = 0;
    tk_print(put, "%d|%d|%u|%x|%08x|%5s|%s|%c|%%|%llu|%lld|%q", -42, 7, 300u, 0xBEEFu, 0x1Au,
             "ab", (const char *)NULL, 'z', 12345678901ULL, -5LL);
    TEST_ASSERT_EQUAL_STRING("-42|7|300|beef|0000001a|   ab|(null)|z|%|12345678901|-5|?", buf);
    nb = 0;
    tk_print(put, "end%");
    TEST_ASSERT_EQUAL_STRING("end", buf);
}

static void test_job_accounting_and_switch_times(void)
{
    tk_tcb_t *a = tt_task(0, "a", 5);
    (void)tt_task(1, "b", 5);
    sim_start();
    tk_job_begin();
    tk_job_end();
    TEST_ASSERT_TRUE(a->stats.max_job_cycles > 0u);
    TEST_ASSERT_TRUE(a->stats.max_job_cycles == a->stats.job_cycles);
    /* switch stamps as switch.S would write them, over several switches */
    for (uint32_t i = 0; i < 4; i++) {
        tk_sw_stamp[0] = 1000u * i;
        tk_sw_stamp[1] = 1000u * i + 50u + 10u * i;
        tk_yield();
        tk_yield();
    }
    const tk_kstats_t *k = tk_kstats();
    TEST_ASSERT_TRUE(k->sw_count >= 3u);
    TEST_ASSERT_TRUE(k->sw_min >= 50u && k->sw_max <= 80u && k->sw_min <= k->sw_max);
    tk_stats_dump(tk_port_putc);
    TEST_ASSERT_NOT_NULL(strstr(sim_out, "switch cycles: n="));
}

static void test_dump_before_any_run(void)
{
    (void)tt_task(0, "a", 5);
    tk_stats_dump(tk_port_putc); /* zero total cycles: no division by zero */
    TEST_ASSERT_NOT_NULL(strstr(sim_out, "  0.0"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_print_formats);
    RUN_TEST(test_job_accounting_and_switch_times);
    RUN_TEST(test_dump_before_any_run);
    return UNITY_END();
}
