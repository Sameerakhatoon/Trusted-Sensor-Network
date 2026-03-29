/*
 * boot_glue.c - repo 2's libraries bound to repo 1's flash driver and to the
 * update agent's interfaces (ADR-006, FW-UPD-08, FW-HLT-03).
 *
 *   upd_boot_if_t   -> bs_read, bs_mark_empty, bs_mark_pending (lib/bootstate)
 *   upd_verify_if_t -> sha256 (lib/crypto) and image_verify (lib/image)
 *   upd_flash_if_t  -> bm_flash_erase_sector, bm_flash_program (repo 1)
 */
#include <string.h>

#include "FreeRTOS.h"
#include "bm_flash.h"
#include "boot_dids.h"
#include "bootstate.h"
#include "fih.h"
#include "image.h"
#include "node.h"
#include "node_hal.h"
#include "root_keys.h"
#include "sha256.h"
#include "tsn_board.h"
#include "upd.h"

static uint32_t last_verify_us;

/* DID 0xFD02 with repo 2's layout: the store's fields from lib/bootstate,
 * the node's own counters from the caller. */
int boot_glue_did_fd02(uint32_t isotp_overruns, uint32_t busoff, uint8_t *out, uint16_t cap)
{
    bs_state_t st;
    bs_stats_t s;
    if (bs_read(&st) != BS_OK) {
        return -1;
    }
    bs_get_stats(&s);
    const boot_fd02_t v = {.meta_seq = st.seq,
                           .meta_writes = s.writes_since_init,
                           .erase_s2 = s.erase_count[0],
                           .erase_s3 = s.erase_count[1],
                           .isotp_overruns = isotp_overruns,
                           .cobs_discards = 0u, /* the application takes no COBS input */
                           .busoff = busoff,
                           .last_verify_us = last_verify_us};
    return boot_did_fd02(&v, out, cap);
}

/* Root public keys: repo 2's tsn::root_keys, the table its bootloader
 * trusts (dev table in dev builds; tsn_root_profile names it). */

/* ---- flash, for the agent and for the boot-state store -------------------- */

static int f_erase(void *ctx, uint32_t addr)
{
    (void)ctx;
    int s = bm_flash_sector_of(addr);
    if (s < 0 || bm_flash_unlock() != BM_OK) {
        return -1;
    }
    int rc = bm_flash_erase_sector(s) == BM_OK ? 0 : -1;
    bm_flash_lock();
    return rc;
}

static int f_program(void *ctx, uint32_t addr, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    if (bm_flash_unlock() != BM_OK) {
        return -1;
    }
    int rc = bm_flash_program(addr, p, n) == BM_OK ? 0 : -1;
    bm_flash_lock();
    return rc;
}

static int f_read(void *ctx, uint32_t addr, uint8_t *p, uint32_t n)
{
    (void)ctx;
    memcpy(p, (const void *)(uintptr_t)addr, n);
    return 0;
}

const upd_flash_if_t g_flash_if = {f_erase, f_program, f_read, NULL};

static int bs_program_words(void *ctx, uint32_t addr, const uint32_t *w, size_t n)
{
    return f_program(ctx, addr, (const uint8_t *)w, (uint32_t)(n * 4u));
}

static int bs_read_cb(void *ctx, uint32_t addr, void *buf, size_t n)
{
    return f_read(ctx, addr, buf, (uint32_t)n);
}

static const bs_flash_if_t bs_flash = {f_erase, bs_program_words, bs_read_cb, NULL};

int boot_glue_init(uint8_t *node_number, uint8_t *active_slot, bool *trial)
{
    /* Repo 1's flash driver refuses writes until told what it must never
     * touch: the bootloader (S0, S1) and the slot we execute from. The
     * running slot is known from VTOR before the boot state is read. */
    uint32_t vtor = *(volatile uint32_t *)0xE000ED08u;
    uint32_t run_base = vtor >= UPD_SLOT_B_BASE ? UPD_SLOT_B_BASE : UPD_SLOT_A_BASE;
    static const bm_flash_range_t boot_ro = {0x08000000u, 0x08008000u};
    bm_flash_range_t ro[2] = {boot_ro, {run_base, run_base + UPD_SLOT_SIZE}};
    if (bm_flash_init(ro, 2) != BM_OK || bm_flash_set_psize(BM_FLASH_PSIZE_X32) != BM_OK) {
        g_node.degraded |= 4u; /* no flash writes: log storage and updates degraded */
    }
    bs_err_t e = bs_init(&bs_flash);
    if (e != BS_OK) {
        node_log(0x0019, 3, 1, (uint32_t)e); /* BOOTSTATE_ERROR: bs_init */
        *node_number = 1;
        return -1;
    }
    bs_config_t cfg;
    *node_number = bs_get_config(&cfg) == BS_OK && cfg.node_number >= 1u && cfg.node_number <= 8u
                       ? cfg.node_number
                       : 1u; /* FW-CAN-01 default */
    bs_state_t st;
    if (bs_read(&st) == BS_OK) {
        /* The slot we run from, not the store's active slot: during a trial
         * the store still names the old slot until the next boot commits. */
        *active_slot = run_base == UPD_SLOT_B_BASE ? 1u : 0u;
        *trial = st.trial_slot == *active_slot;
    }
    return 0;
}

int boot_glue_confirm(void) { return bs_confirm_current() == BS_OK ? 0 : -1; }

int boot_glue_did_fd00(uint8_t out[32])
{
    bs_state_t st;
    if (bs_read(&st) != BS_OK) {
        return -1;
    }
    /* Repo 2's 0xFD00 layout (its section 6.13). Byte 0 mode is 0 (the
     * application), bytes 3..5 the slot states, 8..19 versions. */
    memset(out, 0, 32);
    out[1] = st.active_slot;
    out[2] = g_node.active_slot;
    memcpy(&out[3], st.state, 3);
    out[6] = st.trial_attempts;
    for (int i = 0; i < 2; i++) {
        uint32_t v = st.version[i];
        out[8 + 4 * i] = (uint8_t)(v >> 24);
        out[9 + 4 * i] = (uint8_t)(v >> 16);
        out[10 + 4 * i] = (uint8_t)(v >> 8);
        out[11 + 4 * i] = (uint8_t)v;
    }
    out[20] = (uint8_t)(st.sec_floor >> 24);
    out[21] = (uint8_t)(st.sec_floor >> 16);
    out[22] = (uint8_t)(st.sec_floor >> 8);
    out[23] = (uint8_t)st.sec_floor;
    out[24] = (uint8_t)(st.key_serial_floor >> 8);
    out[25] = (uint8_t)st.key_serial_floor;
    out[26] = st.root_revoked_mask;
    out[27] = st.trial_slot != 0xFFu ? (1u << 5) : 0u;
    /* bit 6: confirm requested, committed at the next boot (repo 2 v0.2.1) */
    out[27] |= bs_fd00_flags(&st);
    out[28] = (uint8_t)(st.seq >> 24);
    out[29] = (uint8_t)(st.seq >> 16);
    out[30] = (uint8_t)(st.seq >> 8);
    out[31] = (uint8_t)st.seq;
    return 32;
}

/* ---- upd_boot_if_t ---------------------------------------------------------- */

static int b_read(void *ctx, upd_boot_info_t *out)
{
    (void)ctx;
    bs_state_t st;
    if (bs_read(&st) != BS_OK) {
        return -1;
    }
    out->active_slot = g_node.active_slot; /* running slot (VTOR), see boot_glue_init */
    out->trial_unconfirmed = st.trial_slot != 0xFFu && !g_node.confirmed;
    out->security_floor = st.sec_floor;
    out->lib_version_ok = true; /* same record format: bs_init accepted the store */
    return 0;
}

static int b_empty(void *ctx, uint8_t slot)
{
    (void)ctx;
    bs_err_t e = bs_mark_empty(slot);
    if (e != BS_OK) {
        node_log(0x0019, 3, 2, (uint32_t)e); /* BOOTSTATE_ERROR: bs_mark_empty */
    }
    return e == BS_OK ? 0 : (e == BS_ERR_STATE ? -2 : -1);
}

static int b_pending(void *ctx, uint8_t slot, const uint8_t d[32], uint32_t v)
{
    (void)ctx;
    return bs_mark_pending(slot, d, v) == BS_OK ? 0 : -1;
}

const upd_boot_if_t g_boot_if = {b_read, b_empty, b_pending, NULL};

/* ---- upd_verify_if_t ---------------------------------------------------- */

static sha256_ctx_t hash;
static void h_init(void *ctx)
{
    (void)ctx;
    sha256_init(&hash);
}
static void h_update(void *ctx, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    sha256_update(&hash, p, n);
}
static void h_final(void *ctx, uint8_t d[32])
{
    (void)ctx;
    sha256_final(&hash, d);
}

static uint8_t v_check(void *ctx, uint32_t base, uint32_t size, const uint8_t digest[32],
                       upd_image_info_t *info)
{
    (void)ctx;
    (void)size;
    bs_state_t st;
    verify_policy_t pol;
    memset(&pol, 0, sizeof pol);
    pol.roots = tsn_root_keys;
    if (bs_read(&st) == BS_OK) {
        pol.app_floor = st.sec_floor;
        pol.key_serial_floor = st.key_serial_floor;
        pol.root_revoked_mask = st.root_revoked_mask;
    }
    /* HW_ID (repo 2 SB-IMG-08): the board identity the bootloader checks,
     * from repo 2's lib/layout/tsn_board.h; the flash size from the
     * register (0x1FFF7A22), which must equal TSN_BOARD_FLASH_KB. */
    pol.board_id = TSN_BOARD_ID;
    pol.board_rev = TSN_BOARD_REV;
    pol.flash_kb = *(volatile const uint16_t *)0x1FFF7A22u;
    pol.kick = NULL;
    image_info_t ii;
    uint8_t reason = 0;
    uint8_t slot = base == UPD_SLOT_A_BASE ? 0u : 1u;
    uint32_t c0 = hal_cycles32();
    uint32_t r = image_verify((const uint8_t *)(uintptr_t)base, base, UPD_SLOT_SIZE, slot,
                              VERIFY_AT_INSTALL, &pol, &ii, &reason);
    last_verify_us = (hal_cycles32() - c0) / (configCPU_CLOCK_HZ / 1000000u); /* DID 0xFD02 */
    info->version = ii.version;
    info->security_counter = ii.sec_counter;
    memcpy(info->digest, ii.digest, sizeof info->digest);
    node_log(0x0014, 1, reason, ii.version);
    if (r != FIH_SUCCESS) {
        return UPD_CHECK_SIGNATURE; /* the reason code is in the event log */
    }
    (void)digest; /* the running hash of the bytes received; the record takes ii.digest */
    return UPD_CHECK_OK;
}

const upd_verify_if_t g_verify_if = {h_init, h_update, h_final, v_check, NULL};
