/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Boot decision, implementing the transition table of spec s6.3.4:
 *
 *   T2  PENDING   -> TRIAL (attempts 1)        verify passes
 *   T3  PENDING   -> BAD                       verify fails
 *   T4  TRIAL     -> TRIAL (attempts + 1)      reset before confirm
 *   T5  TRIAL     -> BAD, rollback             attempts exhausted
 *   T7  TRIAL+req -> CONFIRMED, active, floors re-verify passes
 *   T8  CONFIRMED -> BAD, rollback             active fails verify
 *   T9  CONFIRMED below the new floor          unbootable, no write
 * T1, T6 and T10 are written by the application or by UDS, not here.
 * Plus provisioning (no record yet), golden fallback and recovery.
 */
#include "boot_fsm.h"

#include <string.h>

#include "tsn_layout.h"

static uint32_t max_u32(uint32_t a, uint32_t b)
{
    return (a > b) ? a : b;
}

void boot_policy(const boot_inputs_t *in, const boot_env_t *env, const bs_state_t *st,
                 verify_policy_t *pol)
{
    (void)memset(pol, 0, sizeof(*pol));
    pol->roots = env->roots;
    pol->board_id = env->board_id;
    pol->board_rev = env->board_rev;
    pol->flash_kb = env->flash_kb;
    pol->production = env->production;
    pol->kick = env->kick;
    pol->app_floor = max_u32(st->sec_floor, in->otp_app);
    pol->golden_floor = max_u32(st->golden_sec_floor, in->otp_golden);
    pol->key_serial_floor = (uint16_t)max_u32(st->key_serial_floor, in->otp_keyserial);
    pol->root_revoked_mask = (uint8_t)(st->root_revoked_mask | (uint8_t)in->otp_rootrev);
}

typedef struct {
    const boot_inputs_t *in;
    const boot_env_t *env;
    boot_decision_t *d;
} ctx_t;

/* Verify slot under the floors of the state being built, and for A/B also
 * check that the image is the one the record describes (SB-META-04). */
static uint8_t check_slot(ctx_t *c, uint8_t slot, image_info_t *info)
{
    uint8_t reason = RSN_FLASH;
    verify_policy_t pol;
    boot_policy(c->in, c->env, &c->d->next, &pol);
    c->d->verify_calls++;
    uint32_t rc = c->env->verify(c->env->ctx, slot, &pol, info, &reason);
    if ((rc == FIH_SUCCESS) && (reason == RSN_OK)) {
        if ((slot <= TSN_SLOT_B) && c->d->next.valid &&
            (memcmp(info->digest, c->d->next.digest_prefix[slot], 8u) != 0)) {
            reason = RSN_HASH; /* not the image the record was written for */
        }
    } else if (reason == RSN_OK) {
        reason = RSN_IMG_SIG; /* hardened result disagrees: treat as failure */
    } else {
        /* reason already set */
    }
    return reason;
}

static void set_event(boot_decision_t *d, uint8_t event, uint8_t reason)
{
    d->write = true;
    d->event = event;
    d->reason = reason;
}

static void jump(ctx_t *c, uint8_t slot, uint8_t mode, const image_info_t *info)
{
    c->d->action = BOOT_ACT_JUMP;
    c->d->slot = slot;
    c->d->mode = mode;
    c->d->info = *info;
    c->d->verified = FIH_SUCCESS;
    boot_policy(c->in, c->env, &c->d->next, &c->d->policy);
}

/* Mark a slot BAD unless the failure only means "below the floor" (T9). */
static void fail_slot(ctx_t *c, uint8_t slot, uint8_t reason)
{
    if (reason == RSN_COUNTER_LOW) {
        return;
    }
    c->d->next.state[slot] = BS_ST_BAD;
    set_event(c->d, BS_EV_ROLLBACK, reason);
}

static void provision(ctx_t *c)
{
    boot_decision_t *d = c->d;
    image_info_t info[3];
    bool ok[3] = {false, false, false};

    bs_default_state(&d->next);
    for (uint8_t s = 0u; s < 3u; s++) {
        ok[s] = (check_slot(c, s, &info[s]) == RSN_OK);
        if (ok[s]) {
            d->next.state[s] = BS_ST_CONFIRMED;
            if (s <= TSN_SLOT_B) {
                (void)memcpy(d->next.digest_prefix[s], info[s].digest, 8u);
                d->next.version[s] = info[s].version;
            }
        }
    }
    /* The golden state is CONFIRMED or BAD only (s6.5.2), so a missing
     * golden image is recorded once and never re-verified on every boot. */
    if (!ok[2]) {
        d->next.state[2] = BS_ST_BAD;
    }
    /* The factory image is committed: its counter becomes the floor. */
    d->next.sec_floor = c->in->otp_app;
    for (uint8_t s = 0u; s <= TSN_SLOT_B; s++) {
        if (ok[s]) {
            d->next.sec_floor = max_u32(d->next.sec_floor, info[s].sec_counter);
        }
    }
    d->next.golden_sec_floor = ok[2] ? max_u32(info[2].sec_counter, c->in->otp_golden)
                                     : c->in->otp_golden;
    d->next.key_serial_floor = (uint16_t)c->in->otp_keyserial;
    d->next.root_revoked_mask = (uint8_t)c->in->otp_rootrev;
    d->next.valid = true;
    set_event(d, BS_EV_PROVISION, RSN_OK);

    /* Prefer A, then B; an image below the floor just set stays unbooted. */
    for (uint8_t s = 0u; s <= TSN_SLOT_B; s++) {
        if (ok[s] && (info[s].sec_counter >= d->next.sec_floor)) {
            d->next.active_slot = s;
            jump(c, s, BOOT_MODE_NORMAL, &info[s]);
            return;
        }
    }
    if (ok[2]) {
        d->next.active_slot = TSN_SLOT_GOLDEN;
        jump(c, TSN_SLOT_GOLDEN, BOOT_MODE_GOLDEN, &info[2]);
        return;
    }
    d->action = BOOT_ACT_RECOVERY;
    d->recovery_reason = REC_NO_IMAGE;
}

/* T4, T5, T7 for the slot currently in trial. Returns true if a jump was
 * decided. */
static bool handle_trial(ctx_t *c)
{
    boot_decision_t *d = c->d;
    uint8_t ts = d->next.trial_slot;
    image_info_t info;

    if ((ts > TSN_SLOT_B) || (d->next.state[ts] != BS_ST_TRIAL)) {
        return false;
    }
    if ((d->next.flags & BS_FLAG_CONFIRM_REQ) != 0u) {
        uint8_t r = check_slot(c, ts, &info);
        d->next.flags = (uint8_t)(d->next.flags & (uint8_t)~BS_FLAG_CONFIRM_REQ);
        d->next.trial_slot = TSN_SLOT_NONE;
        d->next.trial_attempts = 0u;
        if (r == RSN_OK) {
            /* T7: commit, and only now raise the floors (SB-CTR-04). */
            d->next.state[ts] = BS_ST_CONFIRMED;
            d->next.active_slot = ts;
            d->next.sec_floor = max_u32(d->next.sec_floor, info.sec_counter);
            d->next.key_serial_floor =
                (uint16_t)max_u32(d->next.key_serial_floor, info.min_key_serial);
            d->next.root_revoked_mask = (uint8_t)(d->next.root_revoked_mask | info.revoke_roots);
            set_event(d, BS_EV_COMMIT, RSN_OK);
            jump(c, ts, BOOT_MODE_NORMAL, &info);
            return true;
        }
        d->next.state[ts] = BS_ST_BAD;
        set_event(d, BS_EV_ROLLBACK, r);
        d->rollback_reason = r;
        return false;
    }
    if (d->next.trial_attempts >= TSN_MAX_TRIAL_ATTEMPTS) {
        /* T5: every reset during a trial counts (SB-BOOT-05). */
        d->next.state[ts] = BS_ST_BAD;
        d->next.trial_slot = TSN_SLOT_NONE;
        d->next.trial_attempts = 0u;
        set_event(d, BS_EV_ROLLBACK, RSN_TRIAL_EXHAUSTED);
        d->rollback_reason = RSN_TRIAL_EXHAUSTED;
        return false;
    }
    uint8_t r = check_slot(c, ts, &info);
    if (r == RSN_OK) {
        d->next.trial_attempts++; /* T4 */
        set_event(d, BS_EV_TRIAL_RETRY, RSN_OK);
        jump(c, ts, BOOT_MODE_TRIAL, &info);
        return true;
    }
    d->next.state[ts] = BS_ST_BAD;
    d->next.trial_slot = TSN_SLOT_NONE;
    d->next.trial_attempts = 0u;
    set_event(d, BS_EV_ROLLBACK, r);
    d->rollback_reason = r;
    return false;
}

/* T2, T3: a PENDING slot is verified and trialled. */
static bool handle_pending(ctx_t *c)
{
    boot_decision_t *d = c->d;
    image_info_t info;

    for (uint8_t s = 0u; s <= TSN_SLOT_B; s++) {
        if (d->next.state[s] != BS_ST_PENDING) {
            continue;
        }
        uint8_t r = check_slot(c, s, &info);
        if (r == RSN_OK) {
            d->next.state[s] = BS_ST_TRIAL;
            d->next.trial_slot = s;
            d->next.trial_attempts = 1u;
            d->next.flags = (uint8_t)(d->next.flags & (uint8_t)~BS_FLAG_CONFIRM_REQ);
            d->next.version[s] = info.version;
            set_event(d, BS_EV_TRIAL_START, RSN_OK);
            jump(c, s, BOOT_MODE_TRIAL, &info);
            return true;
        }
        d->next.state[s] = BS_ST_BAD; /* T3 */
        set_event(d, BS_EV_ROLLBACK, r);
    }
    return false;
}

/* Step 11: the active slot, then the other CONFIRMED slot (T8), then the
 * golden image (SB-BOOT-07), else recovery. */
static void select_image(ctx_t *c)
{
    boot_decision_t *d = c->d;
    image_info_t info;
    uint8_t order[2];
    uint8_t first_fail = RSN_OK;
    uint8_t a = d->next.active_slot;

    if (a == TSN_SLOT_B) {
        order[0] = TSN_SLOT_B;
        order[1] = TSN_SLOT_A;
    } else {
        order[0] = TSN_SLOT_A;
        order[1] = TSN_SLOT_B;
    }
    for (uint8_t i = 0u; i < 2u; i++) {
        uint8_t s = order[i];
        if (d->next.state[s] != BS_ST_CONFIRMED) {
            continue;
        }
        uint8_t r = check_slot(c, s, &info);
        if (r == RSN_OK) {
            uint8_t mode = BOOT_MODE_NORMAL;
            if (s != a) {
                /* T8 rollback to the other confirmed slot (SB-BOOT-06). */
                d->next.active_slot = s;
                set_event(d, BS_EV_ROLLBACK, (first_fail != RSN_OK) ? first_fail : d->reason);
                mode = BOOT_MODE_ROLLBACK;
            } else if (d->rollback_reason != RSN_OK) {
                mode = BOOT_MODE_ROLLBACK; /* a trial was just abandoned */
            } else {
                mode = BOOT_MODE_NORMAL;
            }
            if (first_fail != RSN_OK) {
                d->rollback_reason = first_fail;
            }
            jump(c, s, mode, &info);
            return;
        }
        if (first_fail == RSN_OK) {
            first_fail = r;
        }
        fail_slot(c, s, r);
    }
    if (d->next.state[2] != BS_ST_BAD) {
        uint8_t r = check_slot(c, TSN_SLOT_GOLDEN, &info);
        if (r == RSN_OK) {
            if (d->next.active_slot != TSN_SLOT_GOLDEN) {
                d->next.active_slot = TSN_SLOT_GOLDEN;
                d->next.state[2] = BS_ST_CONFIRMED;
                set_event(d, BS_EV_GOLDEN, (first_fail != RSN_OK) ? first_fail : d->reason);
            }
            if (first_fail != RSN_OK) {
                d->rollback_reason = first_fail;
            }
            jump(c, TSN_SLOT_GOLDEN, BOOT_MODE_GOLDEN, &info);
            return;
        }
        if (r != RSN_COUNTER_LOW) {
            d->next.state[2] = BS_ST_BAD;
            set_event(d, BS_EV_RECOVERY, r);
        }
    }
    d->action = BOOT_ACT_RECOVERY;
    d->recovery_reason = REC_NO_IMAGE;
}

void boot_decide(const boot_inputs_t *in, const boot_env_t *env, boot_decision_t *out)
{
    ctx_t c = {in, env, out};

    (void)memset(out, 0, sizeof(*out));
    out->verified = FIH_FAILURE;
    out->slot = TSN_SLOT_NONE;
    out->next = in->st;

    /* Step 9: recovery requests come before any pending work. */
    if (in->button || in->prog_magic || in->boot_catch ||
        (in->fail_count >= TSN_FAIL_COUNT_LIMIT)) {
        out->action = BOOT_ACT_RECOVERY;
        out->recovery_reason = in->button       ? REC_BUTTON
                               : in->prog_magic ? REC_PROG_MAGIC
                               : in->boot_catch ? REC_BOOT_CATCH
                                                : REC_FAIL_COUNT;
        boot_policy(in, env, &out->next, &out->policy);
        return;
    }
    if (!in->st.valid) {
        provision(&c);
        return;
    }
    /* Tamper and protection flags are recorded once, not on every boot. */
    if (in->otp_tamper && ((out->next.flags & BS_FLAG_OTP_TAMPER) == 0u)) {
        out->next.flags = (uint8_t)(out->next.flags | BS_FLAG_OTP_TAMPER);
        set_event(out, out->next.last_event, out->next.last_reason);
    }
    if (in->prot_mismatch && ((out->next.flags & BS_FLAG_PROT_MISMATCH) == 0u)) {
        out->next.flags = (uint8_t)(out->next.flags | BS_FLAG_PROT_MISMATCH);
        set_event(out, out->next.last_event, out->next.last_reason);
    }
    if (handle_trial(&c)) {
        return;
    }
    if (handle_pending(&c)) {
        return;
    }
    select_image(&c);
}
