/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-30 to UT-36: table-driven boot FSM tests, one per transition row of
 * spec s6.3.4, plus illegal transitions, recovery triggers, the boot-catch
 * window and "no write on a normal boot" (SB-BOOT-01 to SB-BOOT-11,
 * SB-META-04, SB-CTR-04, SB-REC-06).
 * UT-37: handoff vector checks (SB-HO-01).
 * The verifier is faked per slot; the real one is exercised by FI-01.
 */
#include <string.h>

#include "boot_fsm.h"
#include "handoff.h"
#include "tsn_layout.h"
#include "unity.h"

typedef struct {
    uint8_t reason;
    image_info_t info;
} fake_slot_t;

static fake_slot_t fk[3];
static boot_inputs_t in;
static boot_env_t env;
static boot_decision_t d;
static uint8_t roots[3][32];

static uint32_t fake_verify(void *ctx, uint8_t slot, const verify_policy_t *pol, image_info_t *info,
                            uint8_t *reason)
{
    (void)ctx;
    *info = fk[slot].info;
    *reason = fk[slot].reason;
    uint32_t floor = (slot == TSN_SLOT_GOLDEN) ? pol->golden_floor : pol->app_floor;
    if ((*reason == RSN_OK) && (info->sec_counter < floor)) {
        *reason = RSN_COUNTER_LOW;
    }
    return (*reason == RSN_OK) ? FIH_SUCCESS : FIH_FAILURE;
}

static void image(uint8_t slot, uint8_t tag, uint32_t ctr)
{
    fk[slot].reason = RSN_OK;
    (void)memset(&fk[slot].info, 0, sizeof(image_info_t));
    (void)memset(fk[slot].info.digest, tag, 32u);
    fk[slot].info.sec_counter = ctr;
    fk[slot].info.version = 0x01000000u + tag;
    fk[slot].info.trial_deadline_s = 120u;
}

/* State with A CONFIRMED and active, digest tags matching the fakes. */
static void base_state(void)
{
    bs_default_state(&in.st);
    in.st.valid = true;
    in.st.seq = 10u;
    in.st.active_slot = TSN_SLOT_A;
    in.st.state[0] = BS_ST_CONFIRMED;
    in.st.state[2] = BS_ST_CONFIRMED;
    (void)memset(in.st.digest_prefix[0], 0xA1, 8u);
    in.st.sec_floor = 5u;
}

void setUp(void)
{
    (void)memset(&in, 0, sizeof(in));
    (void)memset(&env, 0, sizeof(env));
    (void)memset(fk, 0, sizeof(fk));
    for (int s = 0; s < 3; s++) {
        fk[s].reason = RSN_HDR_MAGIC; /* empty slot by default */
    }
    env.verify = fake_verify;
    env.roots = (const uint8_t(*)[32])roots;
    env.board_id = TSN_BOARD_ID;
    env.board_rev = 1u;
    env.flash_kb = 1024u;
    image(TSN_SLOT_A, 0xA1, 5u);
    image(TSN_SLOT_GOLDEN, 0x60, 1u);
    base_state();
}

void tearDown(void) {}

static void decide(void)
{
    boot_decide(&in, &env, &d);
}

static void pending_b(uint8_t tag, uint32_t ctr)
{
    image(TSN_SLOT_B, tag, ctr);
    in.st.state[1] = BS_ST_PENDING;
    (void)memset(in.st.digest_prefix[1], tag, 8u);
}

static void test_ut30_normal_boot_no_write(void)
{
    decide();
    TEST_ASSERT_EQUAL_UINT8(BOOT_ACT_JUMP, d.action);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_A, d.slot);
    TEST_ASSERT_EQUAL_UINT8(BOOT_MODE_NORMAL, d.mode);
    TEST_ASSERT_FALSE(d.write); /* SB-BOOT-11 (UT-36) */
    TEST_ASSERT_EQUAL_HEX32(FIH_SUCCESS, d.verified);
    TEST_ASSERT_EQUAL_UINT32(1u, d.verify_calls);
}

static void test_ut31_t2_pending_to_trial(void)
{
    pending_b(0xB2, 6u);
    decide();
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_B, d.slot);
    TEST_ASSERT_EQUAL_UINT8(BOOT_MODE_TRIAL, d.mode);
    TEST_ASSERT_TRUE(d.write);
    TEST_ASSERT_EQUAL_UINT8(BS_EV_TRIAL_START, d.event);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_TRIAL, d.next.state[1]);
    TEST_ASSERT_EQUAL_UINT8(1u, d.next.trial_attempts);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_B, d.next.trial_slot);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_A, d.next.active_slot);
    TEST_ASSERT_EQUAL_UINT32(5u, d.next.sec_floor); /* not raised at trial (SB-CTR-04) */
}

static void test_ut31_t3_pending_verify_fails(void)
{
    pending_b(0xB2, 6u);
    fk[1].reason = RSN_IMG_SIG;
    decide();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_BAD, d.next.state[1]);
    TEST_ASSERT_EQUAL_UINT8(BS_EV_ROLLBACK, d.event);
    TEST_ASSERT_EQUAL_UINT8(RSN_IMG_SIG, d.reason);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_A, d.slot);
}

static void test_ut31_pending_digest_mismatch(void)
{
    /* SB-META-04: the slot holds a different image than the record says. */
    pending_b(0xB2, 6u);
    (void)memset(in.st.digest_prefix[1], 0xEE, 8u);
    decide();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_BAD, d.next.state[1]);
    TEST_ASSERT_EQUAL_UINT8(RSN_HASH, d.reason);
}

static void trial_b(uint8_t attempts, bool confirm)
{
    image(TSN_SLOT_B, 0xB2, 7u);
    in.st.state[1] = BS_ST_TRIAL;
    in.st.trial_slot = TSN_SLOT_B;
    in.st.trial_attempts = attempts;
    (void)memset(in.st.digest_prefix[1], 0xB2, 8u);
    if (confirm) {
        in.st.flags |= BS_FLAG_CONFIRM_REQ;
    }
}

static void test_ut32_t4_trial_retry(void)
{
    trial_b(1u, false);
    decide();
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_B, d.slot);
    TEST_ASSERT_EQUAL_UINT8(BOOT_MODE_TRIAL, d.mode);
    TEST_ASSERT_EQUAL_UINT8(2u, d.next.trial_attempts);
    TEST_ASSERT_EQUAL_UINT8(BS_EV_TRIAL_RETRY, d.event);
}

static void test_ut32_t5_attempts_exhausted(void)
{
    trial_b(TSN_MAX_TRIAL_ATTEMPTS, false);
    decide();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_BAD, d.next.state[1]);
    TEST_ASSERT_EQUAL_UINT8(RSN_TRIAL_EXHAUSTED, d.reason);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_A, d.slot);
    TEST_ASSERT_EQUAL_UINT8(BOOT_MODE_ROLLBACK, d.mode);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_NONE, d.next.trial_slot);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_A, d.next.active_slot);
}

static void test_ut32_three_attempts_then_rollback(void)
{
    /* Every reset counts (SB-BOOT-05): boots 1..3 run B, boot 4 rolls back. */
    pending_b(0xB2, 6u);
    for (int boot = 1; boot <= 4; boot++) {
        decide();
        in.st = d.next;
        if (boot <= 3) {
            TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_B, d.slot);
            TEST_ASSERT_EQUAL_UINT8((uint8_t)boot, d.next.trial_attempts);
        } else {
            TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_A, d.slot);
            TEST_ASSERT_EQUAL_HEX8(BS_ST_BAD, d.next.state[1]);
        }
    }
}

static void test_ut31_t7_commit_raises_floors(void)
{
    trial_b(2u, true);
    fk[1].info.min_key_serial = 3u;
    fk[1].info.revoke_roots = 0u;
    decide();
    TEST_ASSERT_EQUAL_UINT8(BS_EV_COMMIT, d.event);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, d.next.state[1]);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_B, d.next.active_slot);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_NONE, d.next.trial_slot);
    TEST_ASSERT_EQUAL_UINT8(0u, d.next.flags & BS_FLAG_CONFIRM_REQ);
    TEST_ASSERT_EQUAL_UINT32(7u, d.next.sec_floor);
    TEST_ASSERT_EQUAL_UINT16(3u, d.next.key_serial_floor);
    TEST_ASSERT_EQUAL_UINT8(BOOT_MODE_NORMAL, d.mode);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, d.next.state[0]); /* old stays as fallback */
}

static void test_ut31_t7_confirm_against_other_image_ignored(void)
{
    /* SB-META-04: the confirm request was recorded for a different digest. */
    trial_b(1u, true);
    (void)memset(in.st.digest_prefix[1], 0x77, 8u);
    decide();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_BAD, d.next.state[1]);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_A, d.slot);
    TEST_ASSERT_EQUAL_UINT32(5u, d.next.sec_floor);
}

static void test_ut33_t8_active_fails_rolls_back(void)
{
    image(TSN_SLOT_B, 0xB2, 5u);
    in.st.state[1] = BS_ST_CONFIRMED;
    (void)memset(in.st.digest_prefix[1], 0xB2, 8u);
    fk[0].reason = RSN_HASH; /* bit rot in A (FI-06) */
    decide();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_BAD, d.next.state[0]);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_B, d.slot);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_B, d.next.active_slot);
    TEST_ASSERT_EQUAL_UINT8(BOOT_MODE_ROLLBACK, d.mode);
    TEST_ASSERT_EQUAL_UINT8(BS_EV_ROLLBACK, d.event);
    TEST_ASSERT_EQUAL_UINT8(RSN_HASH, d.reason);
    TEST_ASSERT_EQUAL_UINT8(RSN_HASH, d.rollback_reason);
}

static void test_ut33_t9_below_floor_not_bad(void)
{
    /* B committed with counter 7; A (counter 5) is now below the floor. */
    image(TSN_SLOT_B, 0xB2, 7u);
    in.st.state[1] = BS_ST_CONFIRMED;
    (void)memset(in.st.digest_prefix[1], 0xB2, 8u);
    in.st.active_slot = TSN_SLOT_B;
    in.st.sec_floor = 7u;
    fk[1].reason = RSN_HASH; /* and now B rots */
    decide();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, d.next.state[0]); /* stays, unbootable */
    TEST_ASSERT_EQUAL_HEX8(BS_ST_BAD, d.next.state[1]);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_GOLDEN, d.slot); /* golden, not the old image */
}

static void test_ut34_golden_then_recovery(void)
{
    fk[0].reason = RSN_HASH;
    decide();
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_GOLDEN, d.slot);
    TEST_ASSERT_EQUAL_UINT8(BOOT_MODE_GOLDEN, d.mode);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_GOLDEN, d.next.active_slot);
    TEST_ASSERT_EQUAL_UINT8(BS_EV_GOLDEN, d.event);
    /* The next golden boot writes nothing. */
    in.st = d.next;
    decide();
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_GOLDEN, d.slot);
    TEST_ASSERT_FALSE(d.write);
    /* Golden corrupt too: recovery, golden marked BAD once. */
    fk[2].reason = RSN_IMG_SIG;
    decide();
    TEST_ASSERT_EQUAL_UINT8(BOOT_ACT_RECOVERY, d.action);
    TEST_ASSERT_EQUAL_UINT8(REC_NO_IMAGE, d.recovery_reason);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_BAD, d.next.state[2]);
    in.st = d.next;
    decide();
    TEST_ASSERT_EQUAL_UINT8(BOOT_ACT_RECOVERY, d.action);
    TEST_ASSERT_FALSE(d.write);
    TEST_ASSERT_EQUAL_UINT32(0u, d.verify_calls);
}

static void test_ut34_trial_from_golden_commits(void)
{
    in.st.state[0] = BS_ST_BAD;
    in.st.active_slot = TSN_SLOT_GOLDEN;
    pending_b(0xB2, 6u);
    decide();
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_B, d.slot);
    in.st = d.next;
    in.st.flags |= BS_FLAG_CONFIRM_REQ;
    decide();
    TEST_ASSERT_EQUAL_UINT8(BS_EV_COMMIT, d.event);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_B, d.next.active_slot);
}

static void test_ut35_recovery_triggers(void)
{
    in.button = true;
    decide();
    TEST_ASSERT_EQUAL_UINT8(BOOT_ACT_RECOVERY, d.action);
    TEST_ASSERT_EQUAL_UINT8(REC_BUTTON, d.recovery_reason);
    TEST_ASSERT_FALSE(d.write);
    in.button = false;
    in.prog_magic = true;
    decide();
    TEST_ASSERT_EQUAL_UINT8(REC_PROG_MAGIC, d.recovery_reason);
    in.prog_magic = false;
    in.boot_catch = true; /* SB-BOOT-09 */
    decide();
    TEST_ASSERT_EQUAL_UINT8(REC_BOOT_CATCH, d.recovery_reason);
    in.boot_catch = false;
    in.fail_count = TSN_FAIL_COUNT_LIMIT - 1u;
    decide();
    TEST_ASSERT_EQUAL_UINT8(BOOT_ACT_JUMP, d.action);
    in.fail_count = TSN_FAIL_COUNT_LIMIT; /* SB-REC-06 */
    decide();
    TEST_ASSERT_EQUAL_UINT8(REC_FAIL_COUNT, d.recovery_reason);
    /* Recovery is requested before pending work runs. */
    pending_b(0xB2, 6u);
    decide();
    TEST_ASSERT_EQUAL_UINT8(BOOT_ACT_RECOVERY, d.action);
    TEST_ASSERT_EQUAL_UINT32(0u, d.verify_calls);
}

static void test_ut36_provisioning(void)
{
    bs_default_state(&in.st);
    decide();
    TEST_ASSERT_TRUE(d.write);
    TEST_ASSERT_EQUAL_UINT8(BS_EV_PROVISION, d.event);
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_A, d.slot);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, d.next.state[0]);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_EMPTY, d.next.state[1]);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, d.next.state[2]);
    TEST_ASSERT_EQUAL_UINT32(5u, d.next.sec_floor);
    TEST_ASSERT_EQUAL_UINT32(1u, d.next.golden_sec_floor);
    TEST_ASSERT_EQUAL_MEMORY(fk[0].info.digest, d.next.digest_prefix[0], 8u);
    /* Nothing valid anywhere: one PROVISION record, then recovery. */
    fk[0].reason = RSN_HDR_MAGIC;
    fk[2].reason = RSN_HDR_MAGIC;
    decide();
    TEST_ASSERT_EQUAL_UINT8(BOOT_ACT_RECOVERY, d.action);
    TEST_ASSERT_TRUE(d.write);
    in.st = d.next;
    decide();
    TEST_ASSERT_FALSE(d.write);
}

static void test_ut36_otp_floor_and_flags(void)
{
    /* OTP floor above the flash floor: effective floor is the max. */
    in.otp_app = 6u;
    decide();
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_GOLDEN, d.slot); /* A (5) below the OTP floor */
    TEST_ASSERT_EQUAL_UINT32(6u, d.policy.app_floor);
    /* Tamper flag recorded once. */
    in.otp_app = 0u;
    in.otp_tamper = true;
    decide();
    TEST_ASSERT_TRUE(d.write);
    TEST_ASSERT_EQUAL_HEX8(BS_FLAG_OTP_TAMPER, d.next.flags & BS_FLAG_OTP_TAMPER);
    in.st = d.next;
    decide();
    TEST_ASSERT_FALSE(d.write);
}

static void test_ut30_illegal_states_never_boot(void)
{
    /* A TRIAL slot that is not the trial slot, PENDING never trialled with
     * a failing verify, BAD and EMPTY: none of them is ever started. */
    image(TSN_SLOT_B, 0xB2, 9u);
    (void)memset(in.st.digest_prefix[1], 0xB2, 8u);
    uint8_t states[] = {BS_ST_TRIAL, BS_ST_BAD, BS_ST_EMPTY};
    for (size_t i = 0u; i < 3u; i++) {
        in.st.state[1] = states[i];
        in.st.trial_slot = TSN_SLOT_NONE;
        decide();
        TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_A, d.slot);
    }
    /* trial_slot pointing at a slot that is not TRIAL: ignored */
    in.st.state[1] = BS_ST_CONFIRMED;
    in.st.trial_slot = TSN_SLOT_B;
    in.st.trial_attempts = 1u;
    decide();
    TEST_ASSERT_EQUAL_UINT8(TSN_SLOT_A, d.slot);
}

static void test_ut37_handoff_checks(void)
{
    handoff_target_t t = {0x08020200u, 0x2001F800u, 0x08020301u};
    uint32_t lo = 0x08020200u;
    uint32_t hi = lo + 4096u;
    TEST_ASSERT_EQUAL_INT(HANDOFF_OK, handoff_check(&t, lo, hi));
    t.initial_msp = 0x2001F808u;
    TEST_ASSERT_EQUAL_INT(HANDOFF_ERR_MSP, handoff_check(&t, lo, hi));
    t.initial_msp = 0x20000004u;
    TEST_ASSERT_EQUAL_INT(HANDOFF_ERR_MSP, handoff_check(&t, lo, hi));
    t.initial_msp = 0x20000000u;
    TEST_ASSERT_EQUAL_INT(HANDOFF_ERR_MSP, handoff_check(&t, lo, hi));
    t.initial_msp = 0x10010000u; /* top of CCM: valid */
    TEST_ASSERT_EQUAL_INT(HANDOFF_OK, handoff_check(&t, lo, hi));
    t.initial_msp = 0x10010008u;
    TEST_ASSERT_EQUAL_INT(HANDOFF_ERR_MSP, handoff_check(&t, lo, hi));
    t.initial_msp = 0x20010000u;
    t.reset_vector = 0x08020300u;
    TEST_ASSERT_EQUAL_INT(HANDOFF_ERR_RESET, handoff_check(&t, lo, hi));
    t.reset_vector = hi | 1u;
    TEST_ASSERT_EQUAL_INT(HANDOFF_ERR_RESET, handoff_check(&t, lo, hi));
    t.reset_vector = 0x08020101u;
    TEST_ASSERT_EQUAL_INT(HANDOFF_ERR_RESET, handoff_check(&t, lo, hi));
    t.reset_vector = 0x08020301u;
    t.vtor = 0x08020100u;
    TEST_ASSERT_EQUAL_INT(HANDOFF_ERR_VTOR, handoff_check(&t, lo, hi));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ut30_normal_boot_no_write);
    RUN_TEST(test_ut30_illegal_states_never_boot);
    RUN_TEST(test_ut31_t2_pending_to_trial);
    RUN_TEST(test_ut31_t3_pending_verify_fails);
    RUN_TEST(test_ut31_pending_digest_mismatch);
    RUN_TEST(test_ut31_t7_commit_raises_floors);
    RUN_TEST(test_ut31_t7_confirm_against_other_image_ignored);
    RUN_TEST(test_ut32_t4_trial_retry);
    RUN_TEST(test_ut32_t5_attempts_exhausted);
    RUN_TEST(test_ut32_three_attempts_then_rollback);
    RUN_TEST(test_ut33_t8_active_fails_rolls_back);
    RUN_TEST(test_ut33_t9_below_floor_not_bad);
    RUN_TEST(test_ut34_golden_then_recovery);
    RUN_TEST(test_ut34_trial_from_golden_commits);
    RUN_TEST(test_ut35_recovery_triggers);
    RUN_TEST(test_ut36_provisioning);
    RUN_TEST(test_ut36_otp_floor_and_flags);
    RUN_TEST(test_ut37_handoff_checks);
    return UNITY_END();
}
