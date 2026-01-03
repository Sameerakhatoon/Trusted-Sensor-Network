/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The bootloader's main: the boot sequence of spec s6.3.2 on the target.
 *
 *  1  IWDG reconfigured first (SB-PROT-07)                    TP_STAGE edge 1
 *  2  reset flags read and cleared; RTC_BKP0R and BKP1R read
 *  3  clocks (repo 1's Reset_Handler ran the 168 MHz tree)    TP_STAGE edge 2
 *  4  MPU on, DWT on
 *  5  measure the bootloader (event 1)
 *  6  protection state from FLASH_OPTCR against the profile (event 2)
 *  7  metadata scan, 8 OTP floors (prod), 9 recovery requests, 10 pending
 *     work, 11 verification: boot_run()                     TP_STAGE edge 3
 * 12  boot share, event log, option bytes locked until reset
 * 13  handoff                                                 TP_JUMP pulse
 */
#include <string.h>

#include "boot_cfg.h"
#include "boot_core.h"
#include "boot_share.h"
#include "handoff.h"
#include "hil_hooks.h"
#include "hal.h"
#include "links.h"
#include "mpu_cfg.h"
#include "protect.h"
#include "recovery.h"
#include "root_keys.h"
#include "sha256.h"
#include "tsn_layout.h"

extern uint32_t __stack_limit;
extern uint32_t g_hal_hclk;

static uds_boot_backend_t g_be;
static uint8_t g_uid[12];
static bl_boot_share_t *const g_share = (bl_boot_share_t *)(uintptr_t)TSN_BOOT_SHARE_BASE;

/* Boot-catch window state (SB-BOOT-09). */
static uint8_t g_catch_req[8];
static size_t g_catch_len;
static uds_link_t g_catch_link;

static void kick(void)
{
    hal_iwdg_kick();
}

static uint32_t verify_cb(void *ctx, uint8_t slot, const verify_policy_t *pol, image_info_t *info,
                          uint8_t *reason)
{
    (void)ctx;
    uint32_t base = tsn_slot_base(slot);
    hal_tp(TP_VERIFY, true);
    uint32_t t0 = hal_cycles();
    uint32_t rc = image_verify(hal_map(base), base, tsn_slot_size(slot), slot, VERIFY_AT_BOOT, pol,
                               info, reason);
    g_share->boot_time_us = hal_cycles() - t0; /* scratch: last verify cycles */
    hal_tp(TP_VERIFY, false);
    return rc;
}

#if TSN_BOOT_CATCH_MS > 0
static void catch_cb(const uint8_t *req, size_t len, uds_link_t link, bool functional, void *ctx)
{
    (void)functional;
    (void)ctx;
    if ((len == 2u) && (req[0] == 0x10u) && ((req[1] & 0x7Fu) == 0x02u)) {
        (void)memcpy(g_catch_req, req, len);
        g_catch_len = len;
        g_catch_link = link;
    }
}
#endif

static uint32_t be_vdd(void *ctx)
{
    (void)ctx;
    return hil_vdd_low() ? 2500u : hal_vdd_mv(); /* HIL-15 hook, fw-hil only */
}
static void be_kick(void *ctx)
{
    (void)ctx;
    hal_iwdg_kick();
}
static void be_reset(void *ctx)
{
    (void)ctx;
    hal_reset();
}
static bool be_tx_idle(void *ctx)
{
    (void)ctx;
    return links_tx_idle();
}
static void be_rng(void *ctx, uint8_t *b, size_t n)
{
    (void)ctx;
    hal_rng_fill(b, n);
}
static const uint8_t *be_map(void *ctx, uint32_t a)
{
    (void)ctx;
    return hal_map(a);
}
static uint32_t be_counter(void *ctx, int which)
{
    (void)ctx;
    uint32_t v = 0u;
    if (which == CTR_ISOTP_OVERRUN) {
        v = links_isotp_overruns();
    } else if (which == CTR_COBS_DISCARD) {
        v = links_cobs_discards();
    } else if (which == CTR_BUSOFF) {
        v = hal_can_busoff();
    } else {
        v = 0u;
    }
    return v;
}

static void measure_region(uint8_t type, uint32_t base, uint32_t len)
{
    uint8_t d[32];
    sha256_ctx_t c;
    sha256_init(&c);
    for (uint32_t off = 0u; off < len; off += 4096u) {
        sha256_update(&c, hal_map(base + off), 4096u);
        hal_iwdg_kick();
    }
    sha256_final(&c, d);
    measure_add(g_share, type, d);
}

int main(void);
int main(void)
{
    hal_init_early();                       /* 1: IWDG first, TP_STAGE edge 1 */
    uint32_t t_start = hal_cycles();
    uint32_t csr = hal_reset_flags();       /* 2 */
    hal_init();
    hal_tp_toggle(TP_STAGE);                /* 3: edge 2 */
    mpu_cfg_apply((uint32_t)&__stack_limit); /* 4 */
    hil_early();                            /* fw-hil only: stack paint, MPU faults */

    measure_begin(g_share);
    measure_region(BSHR_EV_BOOTLOADER, TSN_BL_BASE, TSN_BL_SIZE); /* 5 */

    optbytes_t ob;                          /* 6 */
    optbytes_decode(hal_optcr(), &ob);
    uint8_t canon[4];
    uint8_t d[32];
    optbytes_canonical(&ob, canon);
    sha256(canon, sizeof(canon), d);
    measure_add(g_share, BSHR_EV_OPTBYTES, d);
    bool prot_mismatch = !optbytes_match(&ob, TSN_PRODUCTION != 0);

    hal_uid(g_uid);
    uint32_t bkp0 = hal_bkp_read(TSN_BKP_PROG);
    uint32_t fails = hal_bkp_read(TSN_BKP_FAIL);
    if (bkp0 == TSN_PROG_MAGIC) {
        hal_bkp_write(TSN_BKP_PROG, 0u); /* consume the request */
    }

    boot_platform_t p;
    (void)memset(&p, 0, sizeof(p));
    p.flash = hal_flash_if();
    p.otp = (TSN_USE_OTP != 0) ? hal_otp_if() : NULL;
    p.env.verify = verify_cb;
    p.env.roots = tsn_root_keys;
    p.env.board_id = TSN_BOARD_ID;
    p.env.board_rev = TSN_BOARD_REV;
    p.env.flash_kb = hal_flash_kb();
    p.env.production = (TSN_PRODUCTION != 0);
    p.env.kick = kick;
    p.in.button = hal_button_held(TSN_BUTTON_MS);
    p.in.prog_magic = (bkp0 == TSN_PROG_MAGIC);
    p.in.fail_count = fails;
    p.in.prot_mismatch = prot_mismatch;

    /* Boot-catch window: a 10 02 on either link enters recovery. */
    (void)bs_init(p.flash);
#if TSN_BOOT_CATCH_MS > 0
    /* A preprocessor test, not `if`: with a window of 0 (production) the
     * loop comparison is always false and -Werror=type-limits stops the
     * prod build. */
    {
        links_init(bs_node_index(), catch_cb, NULL);
        uint32_t t0 = hal_ms();
        while (((hal_ms() - t0) < TSN_BOOT_CATCH_MS) && (g_catch_len == 0u)) {
            links_poll();
            hal_iwdg_kick();
        }
        p.in.boot_catch = (g_catch_len != 0u);
        hil_bench();                        /* fw-hil only: FLASHT, OTP15 */
    }
#endif

    boot_decision_t dec;
    boot_result_t res;
    hal_tp_toggle(TP_STAGE);                /* 7..11: edge 3 */
    boot_run(&p, &dec, &res);

    /* The UDS backend serves recovery (and DID data). */
    g_be.flash = p.flash;
    g_be.map = be_map;
    g_be.vdd_mv = be_vdd;
    g_be.kick = be_kick;
    g_be.reset = be_reset;
    g_be.tx_idle = be_tx_idle;
    g_be.rng = be_rng;
    g_be.counter = be_counter;
    g_be.uid = g_uid;
    g_be.base_policy = dec.policy;
    g_be.base_policy.roots = tsn_root_keys;
    g_be.base_policy.board_id = TSN_BOARD_ID;
    g_be.base_policy.board_rev = TSN_BOARD_REV;
    g_be.base_policy.flash_kb = p.env.flash_kb;
    g_be.base_policy.production = (TSN_PRODUCTION != 0);
    g_be.base_policy.kick = kick;
    g_be.prot_mismatch = prot_mismatch;
    g_be.flags_fd00 = optbytes_flags(&ob, TSN_PRODUCTION != 0);
    g_be.bl_version = TSN_BL_VERSION;
    g_be.boot_share = (const uint8_t *)g_share;

    if (dec.action != BOOT_ACT_JUMP) {
        recovery_args_t ra;
        ra.reason = dec.recovery_reason;
        ra.image_bootable = (dec.recovery_reason != REC_NO_IMAGE);
        ra.first_req = (g_catch_len != 0u) ? g_catch_req : NULL;
        ra.first_len = g_catch_len;
        ra.first_link = g_catch_link;
        if (dec.recovery_reason == REC_FAIL_COUNT) {
            hal_bkp_write(TSN_BKP_FAIL, 0u); /* give the image another five tries later */
        }
        hal_led(LED_RED, true);
        recovery_run(&ra, &g_be);
    }

    /* 12: boot share. */
    bs_state_t st;
    (void)bs_read(&st);
    uint8_t meta[BS_RECORD_SIZE];
    bs_encode_record(&st, st.last_event, st.last_reason, meta);
    sha256(meta, sizeof(meta), d);
    measure_add(g_share, BSHR_EV_METADATA, d);
    measure_add(g_share, BSHR_EV_IMAGE, dec.info.digest);
    measure_add(g_share, BSHR_EV_KEYCERT, dec.info.cert_digest);
    g_share->bl_version = TSN_BL_VERSION;
    g_share->boot_mode = dec.mode;
    g_share->boot_slot = dec.slot;
    g_share->trial_attempt = dec.next.trial_attempts;
    /* The flags were cleared at step 2 (RMVF); this is where the
     * application gets them (contract: decoded, repo 1's values). */
    g_share->reset_cause = bshr_reset_decode(csr, hal_standby_flag() ? 1 : 0);
    g_share->csr_flags = (uint8_t)(csr >> 24);
    g_share->rollback_reason = dec.rollback_reason;
    g_share->root_index = dec.info.root_index;
    g_share->key_serial = dec.info.key_serial;
    g_share->img_version = dec.info.version;
    g_share->img_sec_counter = dec.info.sec_counter;
    g_share->sec_floor = dec.policy.app_floor;
    g_share->key_serial_floor = dec.policy.key_serial_floor;
    g_share->trial_deadline_s = dec.info.trial_deadline_s;
    g_share->meta_seq = res.meta_seq;
    g_share->flags = (uint32_t)optbytes_flags(&ob, TSN_PRODUCTION != 0) |
                     ((dec.mode == BOOT_MODE_TRIAL) ? BSHR_FLAG_TRIAL : 0u) |
                     (((st.flags & BS_FLAG_OTP_TAMPER) != 0u) ? BSHR_FLAG_OTP_TAMPER : 0u);
    uint32_t verify_cycles = g_share->boot_time_us; /* scratch from verify_cb */
    g_share->boot_time_us = (hal_cycles() - t_start) / (g_hal_hclk / 1000000u);
    measure_seal(g_share);

    /* SB-REC-06: counted until the application marks "boot OK". */
    hal_bkp_write(TSN_BKP_FAIL, fails + 1u);
    hal_led((dec.mode == BOOT_MODE_TRIAL) ? LED_ORANGE : LED_GREEN, true);

    /* FIH re-check just before the jump (s6.8.5 item 4). */
    handoff_target_t t = {dec.info.vtor, dec.info.initial_msp, dec.info.reset_vector};
    uint32_t lo = tsn_slot_base(dec.slot) + TSN_HDR_REGION;
    if ((dec.verified != FIH_SUCCESS) ||
        (handoff_check(&t, lo, lo + dec.info.payload_size) != HANDOFF_OK) ||
        (memcmp(g_share->event[3].digest, dec.info.digest, 32u) != 0) ||
        (fih_eq_success(dec.verified) != FIH_SUCCESS) || (t.vtor != lo)) {
        hal_reset();
    }
    hil_report(verify_cycles);              /* fw-hil only: PERF line */
    (void)protect_lock_until_reset();       /* SB-PROT-04 */
    hal_tp(TP_JUMP, true);
    hal_tp(TP_JUMP, false);
    mpu_cfg_disable();                      /* SB-HO-04 */
    hal_deinit();                           /* SB-HO-02, IWDG left running (SB-HO-06) */
    handoff_jump(&t);                       /* 13 */
}
