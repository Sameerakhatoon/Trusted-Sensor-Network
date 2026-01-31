/* SPDX-License-Identifier: Apache-2.0 */
#include "fi01.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "boot_core.h"
#include "bootstate.h"
#include "image.h"
#include "imgbuild.h"
#include "otp_counter.h"
#include "tsn_layout.h"

#define PAYLOAD      2048u
#define BURST_WORDS  256u   /* 1 KB per program burst, like a UDS block */
#define MAX_EPOCHS   24u
#define OLD_CTR      5u
#define NEW_CTR      6u
#define NODE_FIRST   3u
#define NODE_SECOND  4u

const char *const fi_outcome_name[FI_OUT_COUNT] = {"OLD",    "NEW_TRIAL", "NEW_CONFIRMED",
                                                   "GOLDEN", "RECOVERY",  "FAIL"};

typedef struct {
    const fi_scenario_t *scn;
    flashsim_snap_t *snap;
    uint8_t new_img[TSN_SLOT_AB_SIZE];
    uint32_t new_len;
    uint8_t old_digest[32];
    uint8_t new_digest[32];
    uint8_t roots[3][32];
} world_t;

static world_t g_w;

/* ---- verification over flashsim ---------------------------------------- */

static uint32_t sim_verify(void *ctx, uint8_t slot, const verify_policy_t *pol, image_info_t *info,
                           uint8_t *reason)
{
    (void)ctx;
    uint32_t base = tsn_slot_base(slot);
    return image_verify(flashsim_ptr(base), base, tsn_slot_size(slot), slot, VERIFY_AT_BOOT, pol,
                        info, reason);
}

static void env_init(boot_env_t *env)
{
    (void)memset(env, 0, sizeof(*env));
    env->verify = sim_verify;
    env->roots = (const uint8_t(*)[32])g_w.roots;
    env->board_id = TSN_BOARD_ID;
    env->board_rev = 1u;
    env->flash_kb = 1024u;
}

static void factory_write(uint32_t base, const uint8_t *img, uint32_t len)
{
    (void)memcpy(flashsim_ptr(base), img, len);
}

static void world_setup(const fi_scenario_t *s)
{
    static uint8_t buf[TSN_SLOT_AB_SIZE];
    imgb_params_t p;
    image_info_t info;
    uint8_t reason;
    verify_policy_t pol;

    if ((g_w.scn == s) && (g_w.snap != NULL)) {
        return;
    }
    if (g_w.snap == NULL) {
        g_w.snap = flashsim_snap_new();
    }
    g_w.scn = s;
    imgb_test_roots(g_w.roots);
    imgb_policy(&pol, (const uint8_t(*)[32])g_w.roots);
    flashsim_reset();

    imgb_defaults(&p, TSN_SLOT_GOLDEN);
    p.payload_size = PAYLOAD;
    p.sec_counter = 1u;
    p.payload_seed = 7u;
    (void)memset(buf, 0xFF, sizeof(buf));
    factory_write(TSN_GOLDEN_BASE, buf, imgb_build(&p, buf, TSN_GOLDEN_SIZE));

    imgb_defaults(&p, TSN_SLOT_A);
    p.payload_size = PAYLOAD;
    p.sec_counter = OLD_CTR;
    p.payload_seed = 1u;
    (void)memset(buf, 0xFF, sizeof(buf));
    factory_write(TSN_SLOT_A_BASE, buf, imgb_build(&p, buf, TSN_SLOT_AB_SIZE));
    (void)image_verify(buf, TSN_SLOT_A_BASE, TSN_SLOT_AB_SIZE, 0u, VERIFY_AT_BOOT, &pol, &info,
                       &reason);
    (void)memcpy(g_w.old_digest, info.digest, 32u);

    imgb_defaults(&p, TSN_SLOT_B);
    p.payload_size = PAYLOAD;
    p.sec_counter = NEW_CTR;
    p.sv_minor = 3u;
    p.payload_seed = 2u;
    (void)memset(g_w.new_img, 0xFF, sizeof(g_w.new_img));
    g_w.new_len = imgb_build(&p, g_w.new_img, TSN_SLOT_AB_SIZE);
    g_w.new_len = (g_w.new_len + 1023u) & ~1023u;
    (void)image_verify(g_w.new_img, TSN_SLOT_B_BASE, TSN_SLOT_AB_SIZE, 1u, VERIFY_AT_BOOT, &pol,
                       &info, &reason);
    (void)memcpy(g_w.new_digest, info.digest, 32u);

    /* First boot provisions the node. */
    {
        boot_platform_t bp;
        boot_decision_t d;
        boot_result_t r;
        (void)memset(&bp, 0, sizeof(bp));
        bp.flash = flashsim_if();
        bp.otp = s->otp ? flashsim_otp_if() : NULL;
        env_init(&bp.env);
        boot_run(&bp, &d, &r);
    }
    (void)bs_init(flashsim_if());
    (void)bs_set_node_number(NODE_FIRST);
    if (s->prefill_free >= 0) {
        bs_stats_t st;
        uint8_t v = 5u;
        /* A compaction leaves the new sector with two records (the
         * carry-forward and the new one), so after it the reachable free
         * counts are cap - 2 down to 0. With the product capacity the
         * requested level is used as 1 to 254; with a small test capacity
         * it wraps into 0 to cap - 2. The first version wrapped into
         * 1 to cap - 1 and, with 4 records per sector, asked for 3 free:
         * unreachable, and the loop below spun forever (found when the
         * cap-4 campaign stopped writing rows). The loop is now bounded. */
        const int cap = (int)TSN_BS_RECORDS_PER_SECTOR;
        int target = (cap > 16) ? ((s->prefill_free % (cap - 1)) + 1) : (s->prefill_free % (cap - 1));
        bs_get_stats(&st);
        for (int guard = 0; (int)st.free_records != target; guard++) {
            if (guard > (4 * cap)) {
                (void)fprintf(stderr, "%s: fill level %d unreachable\n", s->name, target);
                abort();
            }
            (void)bs_set_node_number(v);
            v = (v == 5u) ? 6u : 5u;
            bs_get_stats(&st);
        }
        (void)bs_set_node_number(NODE_FIRST);
    }
    flashsim_snap_save(g_w.snap);
}

/* ---- the application's side ------------------------------------------- */

/* Update agent: empty the slot, erase, program in 1 KB bursts, pre-verify
 * at install strictness, then request the trial (T10, T1). Returns false
 * if power was lost. */
static bool app_update(void)
{
    uint32_t words[BURST_WORDS];
    verify_policy_t pol;
    image_info_t info;
    uint8_t reason;

    if ((bs_mark_empty(TSN_SLOT_B) != BS_OK) && flashsim_dead()) {
        return false;
    }
    for (uint32_t sec = TSN_SLOT_B_BASE; sec < (TSN_SLOT_B_BASE + TSN_SLOT_AB_SIZE);
         sec += 0x20000u) {
        if (flashsim_erase(sec) != 0) {
            return false;
        }
    }
    for (uint32_t off = 0u; off < g_w.new_len; off += BURST_WORDS * 4u) {
        (void)memcpy(words, &g_w.new_img[off], sizeof(words));
        if (flashsim_program(TSN_SLOT_B_BASE + off, words, BURST_WORDS) != 0) {
            return false;
        }
    }
    imgb_policy(&pol, (const uint8_t(*)[32])g_w.roots);
    if (image_verify(flashsim_ptr(TSN_SLOT_B_BASE), TSN_SLOT_B_BASE, TSN_SLOT_AB_SIZE, 1u,
                     VERIFY_AT_INSTALL, &pol, &info, &reason) != FIH_SUCCESS) {
        return true; /* not dead, just not valid: the next epoch retries */
    }
    (void)bs_mark_pending(TSN_SLOT_B, info.digest, info.version);
    return !flashsim_dead();
}

/* ---- invariants -------------------------------------------------------- */

typedef struct {
    uint32_t max_seq;
    uint32_t max_floor;
    uint32_t max_ks;
    char *why;
    size_t why_len;
} inv_t;

static bool fail(inv_t *v, const char *msg)
{
    (void)snprintf(v->why, v->why_len, "%s", msg);
    return false;
}

static uint32_t eff_floor(const bs_state_t *st)
{
    uint32_t f = st->sec_floor;
    if (g_w.scn->otp) {
        otp_ctr_init(flashsim_otp_if());
        uint32_t o = otp_ctr_read(OTP_CTR_APP, NULL);
        f = (o > f) ? o : f;
    }
    return f;
}

static bool check_boot(inv_t *v, const boot_inputs_t *before, const boot_decision_t *d,
                       const boot_result_t *r)
{
    bs_state_t st;
    bs_config_t cfg;
    /* I1 bootable, and with the old image always valid never golden. */
    if (d->action != BOOT_ACT_JUMP) {
        return fail(v, "I1: no image started");
    }
    if (d->slot == TSN_SLOT_GOLDEN) {
        return fail(v, "I1: fell back to golden although the old image is valid");
    }
    /* I2 identity */
    const uint8_t *want = (d->slot == TSN_SLOT_A) ? g_w.old_digest : g_w.new_digest;
    if (memcmp(d->info.digest, want, 32u) != 0) {
        return fail(v, "I2: started an image that is neither old nor new");
    }
    if (d->verified != FIH_SUCCESS) {
        return fail(v, "I1: decision not backed by a passed verification");
    }
    /* I3 monotonic metadata */
    if (r->meta_seq < v->max_seq) {
        return fail(v, "I3: metadata sequence went backwards");
    }
    v->max_seq = r->meta_seq;
    /* I4 monotonic floors, and no image below the floor runs */
    (void)bs_read(&st);
    uint32_t f = eff_floor(&st);
    if ((f < v->max_floor) || (st.key_serial_floor < v->max_ks)) {
        return fail(v, "I4: a floor went down");
    }
    v->max_floor = f;
    v->max_ks = st.key_serial_floor;
    if (d->info.sec_counter < d->policy.app_floor) {
        return fail(v, "I4: started an image below the floor");
    }
    /* I6 no silent BAD */
    for (uint8_t s = 0u; s < 3u; s++) {
        if ((d->next.state[s] == BS_ST_BAD) && (before->st.state[s] != BS_ST_BAD) &&
            (d->reason == 0u)) {
            return fail(v, "I6: slot marked BAD without a reason");
        }
    }
    /* I7 the CONFIG record is never lost */
    (void)bs_get_config(&cfg);
    if (!cfg.valid || ((cfg.node_number != NODE_FIRST) && (cfg.node_number != NODE_SECOND))) {
        return fail(v, "I7: CONFIG record lost or wrong");
    }
    return true;
}

static int classify(const boot_decision_t *d)
{
    int o = FI_OUT_FAIL;
    if (d->action == BOOT_ACT_RECOVERY) {
        o = FI_OUT_RECOVERY;
    } else if (d->slot == TSN_SLOT_GOLDEN) {
        o = FI_OUT_GOLDEN;
    } else if (d->slot == TSN_SLOT_A) {
        o = FI_OUT_OLD;
    } else if (d->mode == BOOT_MODE_TRIAL) {
        o = FI_OUT_NEW_TRIAL;
    } else {
        o = FI_OUT_NEW_CONFIRMED;
    }
    return o;
}

/* ---- the lifecycle driver ---------------------------------------------- */

static int lifecycle(bool cut_armed, char *why, size_t why_len)
{
    inv_t v = {0u, 0u, 0u, why, why_len};
    int first_after_cut = -1;
    bool config_done = !g_w.scn->config_change;
    bool done = false;

    for (uint32_t epoch = 0u; (epoch < MAX_EPOCHS) && !done; epoch++) {
        bool was_cut = flashsim_dead();
        if (was_cut) {
            flashsim_power_on();
        }
        boot_platform_t bp;
        boot_decision_t d;
        boot_result_t r;
        (void)memset(&bp, 0, sizeof(bp));
        bp.flash = flashsim_if();
        bp.otp = g_w.scn->otp ? flashsim_otp_if() : NULL;
        env_init(&bp.env);
        boot_run(&bp, &d, &r);
        if (flashsim_dead()) {
            continue; /* power lost during the boot's own write */
        }
        if (!check_boot(&v, &bp.in, &d, &r)) {
            return FI_OUT_FAIL;
        }
        if (cut_armed && (first_after_cut < 0) && was_cut) {
            first_after_cut = classify(&d);
        }

        bs_state_t st;
        (void)bs_init(flashsim_if());
        (void)bs_read(&st);
        bool running_new = (d.slot == TSN_SLOT_B);
        if (running_new && (d.mode == BOOT_MODE_TRIAL)) {
            if (g_w.scn->good_image) {
                (void)bs_confirm_current(); /* after its self-test */
            }
            continue; /* the bad image hangs: the watchdog resets it */
        }
        if (!config_done) {
            if (bs_set_node_number(NODE_SECOND) == BS_OK) {
                config_done = true;
            } else {
                continue;
            }
        }
        if (g_w.scn->good_image) {
            bool otp_ok = true;
            if (g_w.scn->otp) {
                otp_ctr_init(flashsim_otp_if());
                otp_ok = (otp_ctr_read(OTP_CTR_APP, NULL) >= NEW_CTR);
            }
            if ((st.active_slot == TSN_SLOT_B) && (st.state[1] == BS_ST_CONFIRMED) &&
                (st.trial_slot == TSN_SLOT_NONE) && (st.sec_floor == NEW_CTR) && otp_ok &&
                (memcmp(st.digest_prefix[1], g_w.new_digest, 8u) == 0)) {
                done = true;
                break;
            }
        } else if ((st.state[1] == BS_ST_BAD) && (st.active_slot == TSN_SLOT_A) &&
                   (st.trial_slot == TSN_SLOT_NONE)) {
            done = true;
            break;
        } else {
            /* keep going */
        }
        if ((st.state[1] != BS_ST_PENDING) && (st.state[1] != BS_ST_TRIAL)) {
            (void)app_update();
        }
    }
    if (!done) {
        (void)snprintf(why, why_len, "I5: no progress within %u boots", (unsigned)MAX_EPOCHS);
        return FI_OUT_FAIL;
    }
    /* A normal boot afterwards writes nothing (SB-BOOT-11). */
    {
        boot_platform_t bp;
        boot_decision_t d;
        boot_result_t r;
        (void)memset(&bp, 0, sizeof(bp));
        bp.flash = flashsim_if();
        bp.otp = g_w.scn->otp ? flashsim_otp_if() : NULL;
        env_init(&bp.env);
        uint32_t ops = flashsim_ops();
        boot_run(&bp, &d, &r);
        if (d.write || (flashsim_ops() != ops) || !check_boot(&v, &bp.in, &d, &r)) {
            (void)snprintf(why, why_len, "SB-BOOT-11: final normal boot wrote or failed");
            return FI_OUT_FAIL;
        }
    }
    return (first_after_cut < 0) ? FI_OUT_OLD : first_after_cut;
}

uint32_t fi_count_ops(const fi_scenario_t *s)
{
    char why[128];
    world_setup(s);
    flashsim_snap_load(g_w.snap);
    flashsim_power_on();
    flashsim_clear_ops();
    int rc = lifecycle(false, why, sizeof(why));
    if (rc == FI_OUT_FAIL) {
        (void)printf("uncut lifecycle of %s failed: %s\n", s->name, why);
        return 0u;
    }
    return flashsim_ops();
}

uint8_t fi_op_kind(const fi_scenario_t *s, uint32_t n, uint32_t *addr)
{
    uint8_t kind = 0u;
    (void)fi_count_ops(s);
    flashsim_trace_get(n, &kind, addr);
    return kind;
}

int fi_run(const fi_scenario_t *s, uint32_t n, fs_cut_mode_t mode, uint32_t seed, char *why,
           size_t why_len)
{
    world_setup(s);
    flashsim_snap_load(g_w.snap);
    flashsim_power_on();
    flashsim_clear_ops();
    flashsim_arm_cut(n, mode, seed);
    why[0] = '\0';
    return lifecycle(true, why, why_len);
}
