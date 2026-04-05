/*
 * test_isotp.c - T-HOST-11: SF, FF, CF, FC (CTS, WAIT, OVFLW), sequence
 * errors, N_Cr and N_Bs timeouts, BS and STmin handling.
 * @verifies FW-ISOTP-01 FW-ISOTP-02 FW-ISOTP-03 FW-ISOTP-04 FW-ISOTP-05
 */
#include <string.h>

#include "isotp.h"
#include "unity.h"

static isotp_link_t L;
static uint8_t sent[64][8];
static uint16_t sent_id[64];
static int nsent;

static void cap(void *ctx, uint16_t id, const uint8_t d[8])
{
    (void)ctx;
    if (nsent < 64) {
        sent_id[nsent] = id;
        memcpy(sent[nsent], d, 8);
    }
    nsent++;
}

void setUp(void)
{
    nsent = 0;
    isotp_init(&L, 0x7E8, cap, NULL);
}
void tearDown(void) {}

static isotp_event_t feed(uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3, uint32_t now)
{
    uint8_t f[8] = {b0, b1, b2, b3, 4, 5, 6, 7};
    return isotp_on_frame(&L, f, 8, now);
}

static void test_single_frame_rx(void)
{
    uint8_t f[8] = {0x03, 0x22, 0xF1, 0x89, 0xCC, 0xCC, 0xCC, 0xCC};
    TEST_ASSERT_EQUAL(ISOTP_EV_RX_DONE, isotp_on_frame(&L, f, 8, 0));
    TEST_ASSERT_EQUAL_UINT16(3, L.rx_len);
    TEST_ASSERT_EQUAL_HEX8(0x22, L.rx_buf[0]);
    TEST_ASSERT_EQUAL_INT(0, nsent);
}

static void test_bad_single_frames_ignored(void)
{
    uint8_t zero[8] = {0x00, 1, 2, 3, 4, 5, 6, 7};
    uint8_t eight[8] = {0x08, 1, 2, 3, 4, 5, 6, 7};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, zero, 8, 0));
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, eight, 8, 0));
    uint8_t ff_short[8] = {0x10, 0x05, 1, 2, 3, 4, 5, 6};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, ff_short, 8, 0));
}

/* 20-byte message: FF (6) + CF1 (7) + CF2 (7). FC CTS with BS 8, STmin 1. */
static void test_multi_frame_rx_with_flow_control(void)
{
    uint8_t ff[8] = {0x10, 20, 0, 1, 2, 3, 4, 5};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, ff, 8, 0));
    TEST_ASSERT_EQUAL_INT(1, nsent);
    TEST_ASSERT_EQUAL_HEX16(0x7E8, sent_id[0]);
    uint8_t fc[8] = {0x30, 8, 1, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(fc, sent[0], 8);
    uint8_t cf1[8] = {0x21, 6, 7, 8, 9, 10, 11, 12};
    uint8_t cf2[8] = {0x22, 13, 14, 15, 16, 17, 18, 19};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, cf1, 8, 1));
    TEST_ASSERT_EQUAL(ISOTP_EV_RX_DONE, isotp_on_frame(&L, cf2, 8, 2));
    for (int i = 0; i < 20; i++) {
        TEST_ASSERT_EQUAL_UINT8(i, L.rx_buf[i]);
    }
}

/* 100 bytes: 6 + 14 x 7 = 104, so 14 CFs; after 8 CFs a second FC; the
 * sequence number wraps from 15 to 0. */
static void test_block_size_and_sequence_wrap(void)
{
    uint8_t ff[8] = {0x10, 100, 0, 0, 0, 0, 0, 0};
    (void)isotp_on_frame(&L, ff, 8, 0);
    isotp_event_t ev = ISOTP_EV_NONE;
    uint8_t sn = 1;
    for (int i = 0; i < 14; i++) {
        uint8_t cf[8] = {(uint8_t)(0x20 | sn), 1, 1, 1, 1, 1, 1, 1};
        ev = isotp_on_frame(&L, cf, 8, (uint32_t)i);
        sn = (uint8_t)((sn + 1) & 0xF);
    }
    TEST_ASSERT_EQUAL(ISOTP_EV_RX_DONE, ev);
    TEST_ASSERT_EQUAL_INT(2, nsent); /* the FC after the FF and after CF 8 */
}

static void test_wrong_sequence_aborts(void)
{
    uint8_t ff[8] = {0x10, 20, 0, 1, 2, 3, 4, 5};
    (void)isotp_on_frame(&L, ff, 8, 0);
    uint8_t cf_bad[8] = {0x22, 0, 0, 0, 0, 0, 0, 0};
    TEST_ASSERT_EQUAL(ISOTP_EV_RX_ABORT, isotp_on_frame(&L, cf_bad, 8, 1));
    TEST_ASSERT_FALSE(isotp_rx_busy(&L));
    TEST_ASSERT_EQUAL_UINT32(1, L.err_seq);
    uint8_t cf_late[8] = {0x21, 0, 0, 0, 0, 0, 0, 0};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, cf_late, 8, 2)); /* ignored */
}

static void test_n_cr_timeout(void)
{
    uint8_t ff[8] = {0x10, 20, 0, 1, 2, 3, 4, 5};
    (void)isotp_on_frame(&L, ff, 8, 100);
    TEST_ASSERT_EQUAL_UINT32(1000, isotp_next_due(&L, 100));
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_poll(&L, 1099));
    TEST_ASSERT_EQUAL(ISOTP_EV_RX_ABORT, isotp_poll(&L, 1100));
    TEST_ASSERT_EQUAL_UINT32(1, L.err_timeout);
}

static void test_overflow(void)
{
    L.rx_cap = 64;
    TEST_ASSERT_EQUAL(ISOTP_EV_RX_OVERFLOW, feed(0x10, 65, 0, 0, 0));
    TEST_ASSERT_EQUAL_HEX8(0x32, sent[0][0]);
    TEST_ASSERT_EQUAL(ISOTP_EV_RX_OVERFLOW, feed(0x10, 0x00, 0, 0, 0)); /* > 4095 escape */
}

static void test_new_sf_aborts_reception(void)
{
    (void)feed(0x10, 20, 0, 0, 0);
    TEST_ASSERT_TRUE(isotp_rx_busy(&L));
    uint8_t sf[8] = {0x02, 0x3E, 0x00, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
    TEST_ASSERT_EQUAL(ISOTP_EV_RX_DONE, isotp_on_frame(&L, sf, 8, 1));
    TEST_ASSERT_FALSE(isotp_rx_busy(&L));
}

static void test_single_frame_tx_padded(void)
{
    uint8_t m[3] = {0x50, 0x01, 0x00};
    TEST_ASSERT_EQUAL_INT(0, isotp_send(&L, m, 3, 0));
    uint8_t want[8] = {0x03, 0x50, 0x01, 0x00, 0xCC, 0xCC, 0xCC, 0xCC};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, sent[0], 8);
    TEST_ASSERT_FALSE(isotp_tx_busy(&L));
}

/* 30-byte response: FF, then the tester's FC with BS 2 and STmin 5 ms. */
static void test_multi_frame_tx_honours_bs_and_stmin(void)
{
    uint8_t m[30];
    for (int i = 0; i < 30; i++) {
        m[i] = (uint8_t)i;
    }
    TEST_ASSERT_EQUAL_INT(0, isotp_send(&L, m, 30, 0));
    TEST_ASSERT_EQUAL_HEX8(0x10, sent[0][0]);
    TEST_ASSERT_EQUAL_HEX8(30, sent[0][1]);
    TEST_ASSERT_EQUAL_INT(-1, isotp_send(&L, m, 30, 0)); /* busy */
    uint8_t fc[8] = {0x30, 2, 5, 0, 0, 0, 0, 0};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, fc, 8, 10));
    TEST_ASSERT_EQUAL_INT(2, nsent); /* CF1 at once */
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_poll(&L, 14));
    TEST_ASSERT_EQUAL_INT(2, nsent); /* STmin not yet over */
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_poll(&L, 15));
    TEST_ASSERT_EQUAL_INT(3, nsent); /* CF2: block of 2 done, wait for FC */
    TEST_ASSERT_EQUAL(ISOTP_TX_WAIT_FC, L.tx_state);
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_poll(&L, 100));
    TEST_ASSERT_EQUAL_INT(3, nsent);
    uint8_t fc0[8] = {0x30, 0, 0, 0, 0, 0, 0, 0}; /* BS 0: send everything */
    TEST_ASSERT_EQUAL(ISOTP_EV_TX_DONE, isotp_on_frame(&L, fc0, 8, 101));
    TEST_ASSERT_EQUAL_INT(5, nsent);
    TEST_ASSERT_EQUAL_HEX8(0x24, sent[4][0]);
    TEST_ASSERT_EQUAL_HEX8(29, sent[4][3]); /* last data byte, then padding */
    TEST_ASSERT_EQUAL_HEX8(0xCC, sent[4][4]);
}

static void test_fc_wait_and_n_bs_timeout(void)
{
    uint8_t m[20] = {0};
    (void)isotp_send(&L, m, 20, 0);
    uint8_t wait[8] = {0x31, 0, 0, 0, 0, 0, 0, 0};
    (void)isotp_on_frame(&L, wait, 8, 900);
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_poll(&L, 1500)); /* WAIT restarted N_Bs */
    TEST_ASSERT_EQUAL(ISOTP_EV_TX_ABORT, isotp_poll(&L, 1900));
}

static void test_fc_overflow_aborts_tx(void)
{
    uint8_t m[20] = {0};
    (void)isotp_send(&L, m, 20, 0);
    uint8_t ovf[8] = {0x32, 0, 0, 0, 0, 0, 0, 0};
    TEST_ASSERT_EQUAL(ISOTP_EV_TX_ABORT, isotp_on_frame(&L, ovf, 8, 1));
}

static void test_stmin_decoding(void)
{
    TEST_ASSERT_EQUAL_UINT8(0, isotp_stmin_ms(0x00));
    TEST_ASSERT_EQUAL_UINT8(127, isotp_stmin_ms(0x7F));
    TEST_ASSERT_EQUAL_UINT8(1, isotp_stmin_ms(0xF1));
    TEST_ASSERT_EQUAL_UINT8(1, isotp_stmin_ms(0xF9));
    TEST_ASSERT_EQUAL_UINT8(127, isotp_stmin_ms(0x80));
}

/* Malformed and out-of-place frames are ignored without changing state. */
static void test_malformed_frames(void)
{
    uint8_t f[8] = {0x10, 20, 0, 1, 2, 3, 4, 5};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, f, 0, 0));       /* DLC 0 */
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, f, 7, 0));       /* short FF */
    uint8_t sf[8] = {0x05, 1, 2, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, sf, 3, 0));      /* SF longer than DLC */
    uint8_t fc[2] = {0x30, 0};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, fc, 2, 0));      /* short FC */
    uint8_t fc_idle[8] = {0x30, 0, 0, 0, 0, 0, 0, 0};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, fc_idle, 8, 0)); /* FC while idle */
    uint8_t other[8] = {0x40, 0, 0, 0, 0, 0, 0, 0};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, other, 8, 0));   /* reserved type */
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, f, 8, 0));       /* a real FF */
    uint8_t cf_short[2] = {0x21, 9};
    TEST_ASSERT_EQUAL(ISOTP_EV_NONE, isotp_on_frame(&L, cf_short, 2, 1)); /* CF shorter than due */
    TEST_ASSERT_TRUE(isotp_rx_busy(&L));
    TEST_ASSERT_EQUAL_UINT32(0, isotp_next_due(&L, 5000));               /* N_Cr overdue */
    uint8_t big[ISOTP_BUF_SIZE + 1];
    TEST_ASSERT_EQUAL_INT(-1, isotp_send(&L, big, 0, 0));
    TEST_ASSERT_EQUAL_INT(-1, isotp_send(&L, big, ISOTP_BUF_SIZE + 1u, 0));
}

static void test_next_due_while_sending(void)
{
    uint8_t m[40] = {0};
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, isotp_next_due(&L, 0));
    (void)isotp_send(&L, m, 40, 0);
    TEST_ASSERT_EQUAL_UINT32(1000, isotp_next_due(&L, 0)); /* N_Bs */
    TEST_ASSERT_EQUAL_UINT32(0, isotp_next_due(&L, 2000));
    uint8_t fc[8] = {0x30, 0, 20, 0, 0, 0, 0, 0};
    (void)isotp_on_frame(&L, fc, 8, 10);
    TEST_ASSERT_EQUAL_UINT32(20, isotp_next_due(&L, 10));  /* the next CF after STmin */
    TEST_ASSERT_EQUAL_UINT32(0, isotp_next_due(&L, 40));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_malformed_frames);
    RUN_TEST(test_next_due_while_sending);
    RUN_TEST(test_single_frame_rx);
    RUN_TEST(test_bad_single_frames_ignored);
    RUN_TEST(test_multi_frame_rx_with_flow_control);
    RUN_TEST(test_block_size_and_sequence_wrap);
    RUN_TEST(test_wrong_sequence_aborts);
    RUN_TEST(test_n_cr_timeout);
    RUN_TEST(test_overflow);
    RUN_TEST(test_new_sf_aborts_reception);
    RUN_TEST(test_single_frame_tx_padded);
    RUN_TEST(test_multi_frame_tx_honours_bs_and_stmin);
    RUN_TEST(test_fc_wait_and_n_bs_timeout);
    RUN_TEST(test_fc_overflow_aborts_tx);
    RUN_TEST(test_stmin_decoding);
    return UNITY_END();
}
