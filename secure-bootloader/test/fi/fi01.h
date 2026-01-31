/* SPDX-License-Identifier: Apache-2.0 */
/*
 * FI-01: exhaustive host power-cut simulation (spec s6.19.2 level 1,
 * SB-FI-02, SB-META-07). A lifecycle driver runs the real metadata code,
 * the real boot decision and the real image verifier over flashsim, with
 * real signed images. A power cut lands at operation N (before, torn or
 * after); the driver then keeps rebooting and acting like the application
 * until the update completes, checking the invariants of s6.19.3 after
 * every completed boot.
 */
#ifndef TSN_FI01_H
#define TSN_FI01_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flashsim.h"

typedef struct {
    const char *name;
    bool good_image;      /* the new image confirms (else it never does: rollback) */
    bool otp;             /* production OTP floors in use */
    int  prefill_free;    /* -1: fresh metadata; else free records left in the active sector */
    bool config_change;   /* the app also rewrites the CONFIG record mid-lifecycle */
} fi_scenario_t;

enum {
    FI_OUT_OLD = 0,       /* first boot after the cut ran the old image */
    FI_OUT_NEW_TRIAL,
    FI_OUT_NEW_CONFIRMED,
    FI_OUT_GOLDEN,
    FI_OUT_RECOVERY,
    FI_OUT_FAIL,
    FI_OUT_COUNT
};

extern const char *const fi_outcome_name[FI_OUT_COUNT];

/* Number of flash operations in an uncut lifecycle (and checks it passes). */
uint32_t fi_count_ops(const fi_scenario_t *s);
/* Kind of operation n in the uncut lifecycle (FS_OP_*). */
uint8_t fi_op_kind(const fi_scenario_t *s, uint32_t n, uint32_t *addr);
/* One run with a cut at operation n. Returns an FI_OUT_* code; on
 * FI_OUT_FAIL, why describes the broken invariant. */
int fi_run(const fi_scenario_t *s, uint32_t n, fs_cut_mode_t mode, uint32_t seed, char *why,
           size_t why_len);

#endif /* TSN_FI01_H */
