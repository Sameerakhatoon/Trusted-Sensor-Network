/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-12: the exhaustive power-cut driver behind FI-01, in a quick form for
 * every ctest run: every scenario, every flash operation, before, after,
 * and torn with 3 seeds. The 1,000-seed campaign is fi01_campaign
 * (scripts/fi01.sh), whose CSV is committed under test/fi/results/
 * (SB-META-07, SB-FI-02, SB-FI-05).
 */
#include <stdio.h>

#include "fi01.h"
#include "fi_scenarios.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void run_scenario(const fi_scenario_t *s)
{
    char why[160];
    uint32_t ops = fi_count_ops(s);
    TEST_ASSERT_TRUE_MESSAGE(ops > 0u, "uncut lifecycle failed");
    for (uint32_t n = 0u; n < ops; n++) {
        for (int m = (int)FS_CUT_BEFORE; m <= (int)FS_CUT_AFTER; m++) {
            uint32_t seeds = (m == (int)FS_CUT_TORN) ? 3u : 1u;
            for (uint32_t seed = 1u; seed <= seeds; seed++) {
                int o = fi_run(s, n, (fs_cut_mode_t)m, seed, why, sizeof(why));
                if (o == FI_OUT_FAIL) {
                    char msg[300];
                    (void)snprintf(msg, sizeof(msg), "%s op %u mode %d seed %u: %s", s->name,
                                   (unsigned)n, m, (unsigned)seed, why);
                    TEST_FAIL_MESSAGE(msg);
                }
            }
        }
    }
    (void)printf("%s: %u operations cut\n", s->name, (unsigned)ops);
}

static void test_ut12_all_scenarios(void)
{
#if defined(TSN_FI_CAP4)
    /* Four records per sector: every lifecycle crosses several
     * compactions, so a few scenarios cover it; fi01_campaign_cap4 runs
     * them all. */
    static const size_t pick[] = {1u, 2u, 3u, 10u};
    for (size_t i = 0u; i < sizeof(pick) / sizeof(pick[0]); i++) {
        run_scenario(&k_fi_scenarios[pick[i]]);
    }
#else
    for (size_t i = 0u; i < FI_N_SCENARIOS; i++) {
        run_scenario(&k_fi_scenarios[i]);
    }
#endif
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ut12_all_scenarios);
    return UNITY_END();
}
