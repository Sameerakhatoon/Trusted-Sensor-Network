/* SPDX-License-Identifier: Apache-2.0 */
/* The FI-01 scenario list, shared by the quick ctest run (UT-12) and the
 * full campaign (fi01_campaign). */
#ifndef TSN_FI_SCENARIOS_H
#define TSN_FI_SCENARIOS_H

#include "fi01.h"

static const fi_scenario_t k_fi_scenarios[] = {
    {"update-confirm", true, false, -1, false},
    {"update-confirm-config", true, false, -1, true},
    {"update-rollback", false, false, -1, false},
    {"update-confirm-otp", true, true, -1, false},
    {"compact-free0", true, false, 0, true},
    {"compact-free1", true, false, 1, true},
    {"compact-free2", true, false, 2, true},
    {"compact-free3", true, false, 3, true},
    {"compact-free4", true, false, 4, true},
    {"compact-free5", true, false, 5, true},
    {"compact-rollback-free1", false, false, 1, true},
    {"compact-otp-free2", true, true, 2, false},
};

#define FI_N_SCENARIOS (sizeof(k_fi_scenarios) / sizeof(k_fi_scenarios[0]))

#endif /* TSN_FI_SCENARIOS_H */
