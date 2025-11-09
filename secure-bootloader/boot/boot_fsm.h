/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Boot decision (spec s6.3): a pure function of the newest boot state
 * record, the boot-time inputs and the verification results. It decides
 * which image to start (or recovery) and the at most one record to write.
 * Keeping it pure makes the transition table T1 to T10 testable as a
 * table on the host (UT-30 to UT-36) and lets FI-01 drive it across every
 * power-cut point.
 */
#ifndef TSN_BOOT_FSM_H
#define TSN_BOOT_FSM_H

#include <stdbool.h>
#include <stdint.h>

#include "bootstate.h"
#include "image.h"

/* Global modes (boot share boot_mode). */
#define BOOT_MODE_NORMAL   1u
#define BOOT_MODE_TRIAL    2u
#define BOOT_MODE_ROLLBACK 3u
#define BOOT_MODE_GOLDEN   4u
#define BOOT_MODE_RECOVERY 5u

#define BOOT_ACT_JUMP      1u
#define BOOT_ACT_RECOVERY  2u

/* Why recovery was entered (banner, DID 0xFD00 byte 7 when in recovery). */
#define REC_NONE           0u
#define REC_BUTTON         1u
#define REC_PROG_MAGIC     2u
#define REC_FAIL_COUNT     3u
#define REC_BOOT_CATCH     4u
#define REC_NO_IMAGE       5u

#define TSN_FAIL_COUNT_LIMIT 5u

typedef struct {
    bs_state_t st;              /* newest record (st.valid false: unprovisioned) */
    bool       button;          /* PA0 held >= 100 ms */
    bool       prog_magic;      /* RTC_BKP0R == "PROG" */
    bool       boot_catch;      /* 10 02 received in the catch window */
    uint32_t   fail_count;      /* RTC_BKP1R */
    bool       prot_mismatch;   /* SB-PROT-05 */
    /* OTP floors (0 in the dev profile) */
    uint32_t   otp_app, otp_golden, otp_keyserial, otp_rootrev;
    bool       otp_tamper;
} boot_inputs_t;

typedef struct {
    /* Full verification of one slot under the given policy. */
    uint32_t (*verify)(void *ctx, uint8_t slot, const verify_policy_t *pol, image_info_t *info,
                       uint8_t *reason);
    void *ctx;
    const uint8_t (*roots)[32];
    uint16_t board_id, board_rev, flash_kb;
    bool production;
    void (*kick)(void);
} boot_env_t;

typedef struct {
    uint8_t  action;            /* BOOT_ACT_* */
    uint8_t  slot;              /* slot to start */
    uint8_t  mode;              /* BOOT_MODE_* */
    uint8_t  rollback_reason;   /* reason code of the failure that caused a rollback */
    uint8_t  recovery_reason;   /* REC_* */
    bool     write;             /* a record must be appended before the jump */
    bs_state_t next;
    uint8_t  event, reason;
    image_info_t info;          /* of the image to start */
    uint32_t verified;          /* FIH_SUCCESS only if info comes from a passed verify */
    uint32_t verify_calls;      /* diagnostics and tests */
    verify_policy_t policy;     /* effective floors used */
} boot_decision_t;

void boot_decide(const boot_inputs_t *in, const boot_env_t *env, boot_decision_t *out);

/* Effective floors: max of the flash record and OTP (SB-CTR-05). */
void boot_policy(const boot_inputs_t *in, const boot_env_t *env, const bs_state_t *st,
                 verify_policy_t *pol);

#endif /* TSN_BOOT_FSM_H */
