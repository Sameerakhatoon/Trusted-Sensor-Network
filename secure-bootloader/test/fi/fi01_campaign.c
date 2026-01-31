/* SPDX-License-Identifier: Apache-2.0 */
/*
 * FI-01 full campaign: every scenario, every flash operation, cuts before,
 * after, and torn with N seeds (default 1,000). Writes one CSV row per
 * (scenario, operation, mode) with the outcome counts, as SB-FI-05 asks,
 * and prints a summary. Exit status 1 if any run failed an invariant.
 *
 *   fi01_campaign [seeds] [out.csv]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fi01.h"
#include "fi_scenarios.h"

static const char *kind_name(uint8_t k)
{
    return (k == FS_OP_ERASE) ? "erase" : (k == FS_OP_PROGRAM) ? "program" : "otp";
}

int main(int argc, char **argv)
{
    uint32_t seeds = (argc > 1) ? (uint32_t)strtoul(argv[1], NULL, 10) : 1000u;
    const char *out = (argc > 2) ? argv[2] : "fi01.csv";
    FILE *f = fopen(out, "w");
    uint64_t total_runs = 0u;
    uint64_t total_fail = 0u;
    uint64_t by_out[FI_OUT_COUNT] = {0};
    time_t t0 = time(NULL);
    char why[160];

    if (f == NULL) {
        return 2;
    }
    (void)fprintf(f, "campaign,scenario,op,kind,addr,mode,runs,OLD,NEW_TRIAL,NEW_CONFIRMED,"
                     "GOLDEN,RECOVERY,FAIL,first_failure\n");
    for (size_t si = 0u; si < FI_N_SCENARIOS; si++) {
        const fi_scenario_t *s = &k_fi_scenarios[si];
        uint32_t ops = fi_count_ops(s);
        if (ops == 0u) {
            (void)printf("scenario %s: uncut lifecycle failed\n", s->name);
            return 1;
        }
        uint64_t s_runs = 0u;
        uint64_t s_fail = 0u;
        for (uint32_t n = 0u; n < ops; n++) {
            uint32_t addr = 0u;
            uint8_t kind = fi_op_kind(s, n, &addr);
            for (int m = (int)FS_CUT_BEFORE; m <= (int)FS_CUT_AFTER; m++) {
                uint32_t runs = (m == (int)FS_CUT_TORN) ? seeds : 1u;
                uint32_t cnt[FI_OUT_COUNT] = {0};
                char first[200] = "";
                for (uint32_t seed = 1u; seed <= runs; seed++) {
                    int o = fi_run(s, n, (fs_cut_mode_t)m, seed, why, sizeof(why));
                    cnt[o]++;
                    by_out[o]++;
                    if ((o == FI_OUT_FAIL) && (first[0] == '\0')) {
                        (void)snprintf(first, sizeof(first), "seed %u: %s", (unsigned)seed, why);
                    }
                }
                const char *mn = (m == (int)FS_CUT_BEFORE) ? "before"
                                 : (m == (int)FS_CUT_TORN) ? "torn"
                                                           : "after";
                (void)fprintf(f, "FI-01,%s,%u,%s,0x%08x,%s,%u,%u,%u,%u,%u,%u,%u,%s\n", s->name,
                              (unsigned)n, kind_name(kind), (unsigned)addr, mn, (unsigned)runs,
                              cnt[0], cnt[1], cnt[2], cnt[3], cnt[4], cnt[5], first);
                s_runs += runs;
                s_fail += cnt[FI_OUT_FAIL];
            }
        }
        (void)printf("%-24s ops %4u  runs %8llu  fail %llu\n", s->name, (unsigned)ops,
                     (unsigned long long)s_runs, (unsigned long long)s_fail);
        total_runs += s_runs;
        total_fail += s_fail;
    }
    (void)fclose(f);
    (void)printf("FI-01 total: %llu cuts, %llu FAIL; outcomes:", (unsigned long long)total_runs,
                 (unsigned long long)total_fail);
    for (int o = 0; o < FI_OUT_COUNT; o++) {
        (void)printf(" %s=%llu", fi_outcome_name[o], (unsigned long long)by_out[o]);
    }
    (void)printf("\nseeds per torn cut: %u, elapsed %ld s\n", (unsigned)seeds,
                 (long)(time(NULL) - t0));
    return (total_fail == 0u) ? 0 : 1;
}
