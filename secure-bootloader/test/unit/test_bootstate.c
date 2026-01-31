/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-10 metadata append and read: newest selection, sequence order (SB-META-01, -02, -08)
 * UT-11 compaction: sector swap after the capacity, header first (SB-META-05, -06)
 * UT-13 torn record ignored, previous one used (SB-META-03)
 * UT-14 torn erase: random bytes never selected (SB-META-02)
 * UT-15 corrupted sector header and the sequence-jump rule (SB-META-06)
 * plus the CONFIG record and the application-side API rules.
 */
#include <string.h>

#include "bootstate.h"
#include "crc32.h"
#include "flashsim.h"
#include "test_util.h"
#include "tsn_layout.h"
#include "unity.h"

static bs_state_t st;
static uint8_t dg[32];

void setUp(void)
{
    flashsim_reset();
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_init(flashsim_if()));
    for (int i = 0; i < 32; i++) {
        dg[i] = (uint8_t)(0xA0 + i);
    }
}

void tearDown(void) {}

static void reboot(void)
{
    flashsim_power_on();
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_init(flashsim_if()));
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_read(&st));
}

/* A provisioned state: A confirmed and active. */
static void provision(void)
{
    bs_state_t s;
    bs_default_state(&s);
    s.active_slot = TSN_SLOT_A;
    s.state[0] = BS_ST_CONFIRMED;
    s.state[2] = BS_ST_CONFIRMED;
    (void)memcpy(s.digest_prefix[0], dg, 8u);
    s.version[0] = 0x01000000u;
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_boot_transition(&s, BS_EV_PROVISION, 0u));
}

static void test_ut10_empty_device_is_unprovisioned(void)
{
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_read(&st));
    TEST_ASSERT_FALSE(st.valid);
    TEST_ASSERT_EQUAL_HEX8(TSN_SLOT_NONE, st.active_slot);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_EMPTY, st.state[0]);
    /* Application operations refuse an unprovisioned store. */
    TEST_ASSERT_EQUAL_INT(BS_ERR_STATE, bs_mark_pending(1u, dg, 1u));
}

static void test_ut10_append_and_read_newest(void)
{
    provision();
    reboot();
    TEST_ASSERT_TRUE(st.valid);
    TEST_ASSERT_EQUAL_UINT32(1u, st.seq);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, st.state[0]);
    TEST_ASSERT_EQUAL_UINT8(BS_EV_PROVISION, st.last_event);
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_pending(1u, dg, 0x01020003u));
    reboot();
    TEST_ASSERT_EQUAL_UINT32(2u, st.seq);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_PENDING, st.state[1]);
    TEST_ASSERT_EQUAL_MEMORY(dg, st.digest_prefix[1], 8u);
    TEST_ASSERT_EQUAL_HEX32(0x01020003u, st.version[1]);
    /* Header at the sector start, records after it, CRC last word valid. */
    uint8_t *s2 = flashsim_ptr(TSN_BS_SECTOR_A);
    TEST_ASSERT_EQUAL_HEX32(BS_SEC_MAGIC, (uint32_t)s2[0] | (uint32_t)s2[1] << 8 |
                                              (uint32_t)s2[2] << 16 | (uint32_t)s2[3] << 24);
    uint8_t *r0 = s2 + 64;
    uint32_t crc = (uint32_t)r0[60] | (uint32_t)r0[61] << 8 | (uint32_t)r0[62] << 16 |
                   (uint32_t)r0[63] << 24;
    TEST_ASSERT_EQUAL_HEX32(crc32(r0, 60u), crc);
    TEST_ASSERT_EQUAL_UINT32(0u, flashsim_overwrites());
}

static void test_ut10_record_codec_roundtrip(void)
{
    bs_state_t a;
    bs_state_t b;
    uint8_t rec[64];
    bs_default_state(&a);
    a.seq = 77u;
    a.active_slot = 1u;
    a.trial_slot = 0u;
    a.trial_attempts = 2u;
    a.flags = BS_FLAG_CONFIRM_REQ | BS_FLAG_OTP_TAMPER;
    a.state[0] = BS_ST_TRIAL;
    a.state[1] = BS_ST_CONFIRMED;
    a.sec_floor = 9u;
    a.golden_sec_floor = 3u;
    a.key_serial_floor = 4u;
    a.root_revoked_mask = 1u;
    a.boot_count = 1234u;
    bs_encode_record(&a, BS_EV_TRIAL_RETRY, 0x0Bu, rec);
    TEST_ASSERT_EQUAL_HEX8(0xFBu, rec[0x0F]); /* unused flag bits stay 1 */
    TEST_ASSERT_EQUAL_HEX8(0xFFu, rec[0x1D]);
    TEST_ASSERT_TRUE(bs_decode_record(rec, &b));
    TEST_ASSERT_EQUAL_UINT32(77u, b.seq);
    TEST_ASSERT_EQUAL_UINT8(0x03u, b.flags);
    TEST_ASSERT_EQUAL_UINT8(BS_EV_TRIAL_RETRY, b.last_event);
    TEST_ASSERT_EQUAL_UINT8(0x0Bu, b.last_reason);
    TEST_ASSERT_EQUAL_UINT32(1234u, b.boot_count);
    /* Impossible field values are corrupt even with a good CRC. */
    rec[0x0C] = 0x12u;
    uint32_t c = crc32(rec, 60u);
    rec[60] = (uint8_t)c;
    rec[61] = (uint8_t)(c >> 8);
    rec[62] = (uint8_t)(c >> 16);
    rec[63] = (uint8_t)(c >> 24);
    TEST_ASSERT_FALSE(bs_decode_record(rec, &b));
}

static void test_ut11_compaction_after_capacity(void)
{
    provision();
    /* Fill S2 record by record; the 256th record must land in S3. */
    bs_stats_t stats;
    uint32_t written = 1u;
    bs_get_stats(&stats);
    TEST_ASSERT_EQUAL_UINT8(0u, stats.active_sector);
    while (stats.active_sector == 0u) {
        if ((written % 2u) == 1u) {
            TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_pending(1u, dg, 5u));
        } else {
            TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_empty(1u));
        }
        written++;
        bs_get_stats(&stats);
    }
    TEST_ASSERT_EQUAL_UINT32(TSN_BS_RECORDS_PER_SECTOR + 1u, written);
    TEST_ASSERT_EQUAL_UINT8(1u, stats.active_sector);
    TEST_ASSERT_EQUAL_UINT16(TSN_BS_RECORDS_PER_SECTOR - 1u, stats.free_records);
    if ((written % 2u) == 0u) {
        TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_empty(1u)); /* leave B EMPTY */
    }
    /* A sector without a valid header has an unknown history, so its first
     * header takes the highest known count plus one (never undercounts). */
    TEST_ASSERT_EQUAL_UINT32(2u, stats.erase_count[1]);
    reboot();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_EMPTY, st.state[1]);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, st.state[0]);
    /* Keep going until S2 is reused: it must be erased first. */
    uint32_t e0 = flashsim_erase_count(TSN_BS_SECTOR_A);
    while (stats.active_sector == 1u) {
        TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_pending(1u, dg, 6u));
        TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_empty(1u));
        bs_get_stats(&stats);
    }
    TEST_ASSERT_EQUAL_UINT32(e0 + 1u, flashsim_erase_count(TSN_BS_SECTOR_A));
    TEST_ASSERT_EQUAL_UINT32(2u, stats.erase_count[0]);
    TEST_ASSERT_EQUAL_UINT32(0u, flashsim_overwrites());
    reboot();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, st.state[0]);
}

static void test_ut11_config_carried_across_compaction(void)
{
    provision();
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_set_node_number(3u));
    TEST_ASSERT_EQUAL_UINT8(2u, bs_node_index());
    bs_stats_t stats;
    for (int round = 0; round < 6; round++) {
        uint8_t start;
        bs_get_stats(&stats);
        start = stats.active_sector;
        while (stats.active_sector == start) {
            TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_pending(1u, dg, 1u));
            TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_empty(1u));
            bs_get_stats(&stats);
        }
        reboot();
        bs_config_t cfg;
        TEST_ASSERT_EQUAL_INT(BS_OK, bs_get_config(&cfg));
        TEST_ASSERT_TRUE(cfg.valid);
        TEST_ASSERT_EQUAL_UINT8(3u, cfg.node_number);
    }
    /* Changing the node number writes one CONFIG record. */
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_set_node_number(8u));
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_set_node_number(8u)); /* idempotent */
    reboot();
    TEST_ASSERT_EQUAL_UINT8(7u, bs_node_index());
    TEST_ASSERT_EQUAL_INT(BS_ERR_ARG, bs_set_node_number(0u));
    TEST_ASSERT_EQUAL_INT(BS_ERR_ARG, bs_set_node_number(9u));
}

static void test_ut13_torn_record_ignored(void)
{
    provision();
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_pending(1u, dg, 2u));
    /* Cut the next record between its data words and its CRC word. */
    flashsim_clear_ops();
    flashsim_arm_cut(1u, FS_CUT_BEFORE, 1u);
    TEST_ASSERT_EQUAL_INT(BS_ERR_FLASH, bs_mark_empty(1u));
    reboot();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_PENDING, st.state[1]); /* the old state wins */
    TEST_ASSERT_EQUAL_UINT32(2u, st.seq);
    /* The half-written location is skipped, never programmed over. */
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_empty(1u));
    reboot();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_EMPTY, st.state[1]);
    TEST_ASSERT_EQUAL_UINT32(0u, flashsim_overwrites());
}

static void test_ut14_torn_erase_garbage_never_selected(void)
{
    provision();
    /* Simulate a sector left with random bytes by a torn erase. */
    tu_srand(99u);
    uint8_t *s3 = flashsim_ptr(TSN_BS_SECTOR_B);
    for (uint32_t i = 0u; i < TSN_BS_SECTOR_SIZE; i++) {
        s3[i] = (uint8_t)tu_rand();
    }
    reboot();
    TEST_ASSERT_TRUE(st.valid);
    TEST_ASSERT_EQUAL_UINT32(1u, st.seq);
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, st.state[0]);
    /* The garbage sector is erased before it is ever written. */
    for (uint32_t i = 0u; i < TSN_BS_RECORDS_PER_SECTOR + 2u; i++) {
        TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_pending(1u, dg, i));
        TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_empty(1u));
    }
    TEST_ASSERT_TRUE(flashsim_erase_count(TSN_BS_SECTOR_B) >= 1u);
    reboot();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, st.state[0]);
}

static void put_record(uint32_t addr, const bs_state_t *s)
{
    uint8_t rec[64];
    uint32_t w[16];
    bs_encode_record(s, BS_EV_COMMIT, 0u, rec);
    (void)memcpy(w, rec, 64u);
    TEST_ASSERT_EQUAL_INT(0, flashsim_program(addr, w, 16u));
}

static void test_ut15_sequence_jump_rule(void)
{
    provision();
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_pending(1u, dg, 2u));
    /* A CRC-valid record far in the future (as garbage might be) loses. */
    bs_state_t evil;
    bs_default_state(&evil);
    evil.seq = 2u + BS_SEQ_MAX_JUMP + 100u;
    evil.active_slot = TSN_SLOT_B;
    evil.state[1] = BS_ST_CONFIRMED;
    put_record(TSN_BS_SECTOR_A + 64u * 10u, &evil);
    reboot();
    TEST_ASSERT_EQUAL_UINT32(2u, st.seq);
    TEST_ASSERT_EQUAL_HEX8(TSN_SLOT_A, st.active_slot);
    /* Within the window it is accepted as the newest. */
    evil.seq = 2u + 10u;
    put_record(TSN_BS_SECTOR_A + 64u * 11u, &evil);
    reboot();
    TEST_ASSERT_EQUAL_UINT32(12u, st.seq);
}

static void test_ut15_corrupt_header_records_count_but_no_append(void)
{
    provision();
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_pending(1u, dg, 2u));
    /* Clear bits in S2's header CRC: header invalid, records still valid. */
    uint32_t w = 0u;
    TEST_ASSERT_EQUAL_INT(0, flashsim_program(TSN_BS_SECTOR_A + 60u, &w, 1u));
    reboot();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_PENDING, st.state[1]);
    /* The next append must go to a freshly prepared S3. */
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_empty(1u));
    bs_stats_t stats;
    bs_get_stats(&stats);
    TEST_ASSERT_EQUAL_UINT8(1u, stats.active_sector);
    reboot();
    TEST_ASSERT_EQUAL_HEX8(BS_ST_EMPTY, st.state[1]);
}

static void test_app_api_rules(void)
{
    provision();
    /* Running slot (A) cannot be marked empty or pending. */
    TEST_ASSERT_EQUAL_INT(BS_ERR_STATE, bs_mark_empty(0u));
    TEST_ASSERT_EQUAL_INT(BS_ERR_STATE, bs_mark_pending(0u, dg, 1u));
    TEST_ASSERT_EQUAL_INT(BS_ERR_ARG, bs_mark_pending(2u, dg, 1u));
    /* No trial running: nothing to confirm. */
    TEST_ASSERT_EQUAL_INT(BS_ERR_STATE, bs_confirm_current());
    /* B empty -> pending; pending again refused until emptied. */
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_pending(1u, dg, 1u));
    TEST_ASSERT_EQUAL_INT(BS_ERR_STATE, bs_mark_pending(1u, dg, 1u));
    /* Marking EMPTY when already EMPTY writes nothing. */
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_empty(1u));
    bs_stats_t a;
    bs_stats_t b;
    bs_get_stats(&a);
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_empty(1u));
    bs_get_stats(&b);
    TEST_ASSERT_EQUAL_UINT32(a.writes_since_init, b.writes_since_init);
    /* Bootloader puts B into TRIAL; the app may confirm it once. */
    bs_read(&st);
    st.state[1] = BS_ST_TRIAL;
    st.trial_slot = 1u;
    st.trial_attempts = 1u;
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_boot_transition(&st, BS_EV_TRIAL_START, 0u));
    TEST_ASSERT_EQUAL_INT(BS_ERR_STATE, bs_mark_empty(1u)); /* running trial */
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_confirm_current());
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_confirm_current());
    reboot();
    TEST_ASSERT_EQUAL_HEX8(BS_FLAG_CONFIRM_REQ, st.flags & BS_FLAG_CONFIRM_REQ);
    TEST_ASSERT_EQUAL_UINT32(2u, st.boot_count); /* PROVISION 1, TRIAL_START 2 */
}

/* 0xFD00 byte 27 bit 6: set from the confirm request until the commit at boot. */
static void test_fd00_confirm_request_bit(void)
{
    bs_state_t none;
    bs_default_state(&none);
    TEST_ASSERT_EQUAL_HEX8(0u, bs_fd00_flags(&none));
    TEST_ASSERT_EQUAL_HEX8(0u, bs_fd00_flags(NULL));

    provision();
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_mark_pending(1u, dg, 1u));
    bs_read(&st);
    TEST_ASSERT_EQUAL_HEX8(0u, bs_fd00_flags(&st)); /* PENDING */
    st.state[1] = BS_ST_TRIAL;
    st.trial_slot = 1u;
    st.trial_attempts = 1u;
    st.flags = (uint8_t)(st.flags & (uint8_t)~BS_FLAG_CONFIRM_REQ);
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_boot_transition(&st, BS_EV_TRIAL_START, 0u));
    bs_read(&st);
    TEST_ASSERT_EQUAL_HEX8(0u, bs_fd00_flags(&st)); /* trial, no request yet */

    TEST_ASSERT_EQUAL_INT(BS_OK, bs_confirm_current());
    bs_read(&st);
    TEST_ASSERT_EQUAL_HEX8(BS_FD00_CONFIRM_REQ, bs_fd00_flags(&st));
    reboot(); /* survives a reset that has not committed yet */
    TEST_ASSERT_EQUAL_HEX8(BS_FD00_CONFIRM_REQ, bs_fd00_flags(&st));
    TEST_ASSERT_EQUAL_HEX8(BS_ST_TRIAL, st.state[1]);

    /* The flag alone, with no TRIAL slot, is not reported. */
    bs_state_t odd = st;
    odd.state[1] = BS_ST_CONFIRMED;
    TEST_ASSERT_EQUAL_HEX8(0u, bs_fd00_flags(&odd));
    odd = st;
    odd.trial_slot = TSN_SLOT_NONE;
    TEST_ASSERT_EQUAL_HEX8(0u, bs_fd00_flags(&odd));

    /* The bootloader's commit (boot_fsm.c T7) clears it. */
    st.flags = (uint8_t)(st.flags & (uint8_t)~BS_FLAG_CONFIRM_REQ);
    st.trial_slot = TSN_SLOT_NONE;
    st.trial_attempts = 0u;
    st.state[1] = BS_ST_CONFIRMED;
    st.active_slot = 1u;
    TEST_ASSERT_EQUAL_INT(BS_OK, bs_boot_transition(&st, BS_EV_COMMIT, 0u));
    reboot();
    TEST_ASSERT_EQUAL_HEX8(0u, bs_fd00_flags(&st));
    TEST_ASSERT_EQUAL_HEX8(BS_ST_CONFIRMED, st.state[1]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ut10_empty_device_is_unprovisioned);
    RUN_TEST(test_ut10_append_and_read_newest);
    RUN_TEST(test_ut10_record_codec_roundtrip);
    RUN_TEST(test_ut11_compaction_after_capacity);
    RUN_TEST(test_ut11_config_carried_across_compaction);
    RUN_TEST(test_ut13_torn_record_ignored);
    RUN_TEST(test_ut14_torn_erase_garbage_never_selected);
    RUN_TEST(test_ut15_sequence_jump_rule);
    RUN_TEST(test_ut15_corrupt_header_records_count_but_no_append);
    RUN_TEST(test_app_api_rules);
    RUN_TEST(test_fd00_confirm_request_bit);
    return UNITY_END();
}
