/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-20 single frame, both directions, padding 0xCC, short DLC accepted (SB-ISO-02, -03)
 * UT-21 multi-frame receive: FF, FC sent with BS/STmin, CFs, sequence wrap (SB-ISO-05)
 * UT-22 multi-frame send honouring the tester's BS and STmin (SB-ISO-05)
 * UT-23 FF announcing more than 1,100 bytes gets FC overflow (SB-ISO-04)
 * UT-24 sequence error, N_Cr and N_Bs expiry (SB-ISO-06)
 */
#include <string.h>

#include "isotp.h"
#include "unity.h"

#define RX 0x7E2u
#define TX 0x7EAu
#define FN 0x7DFu

static can_frame_t sent[600];
static int nsent;
static uint32_t t_ms;
static isotp_ctx_t c;

static int fake_send(void *ctx, const can_frame_t *f)
{
    (void)ctx;
    if (nsent < 600) {
        sent[nsent++] = *f;
    }
    return 0;
}

static uint32_t fake_now(void *ctx)
{
    (void)ctx;
    return t_ms;
}

static const can_if_t can = {fake_send, NULL};
static const clock_if_t clk = {fake_now, NULL};

static void setup(uint8_t bs, uint8_t stmin)
{
    isotp_cfg_t cfg = {RX, TX, FN, bs, stmin, 0xCCu, 1000u, 1000u};
    isotp_init(&c, &cfg, &can, &clk);
    nsent = 0;
}

void setUp(void)
{
    t_ms = 1000u;
    setup(0u, 0u);
}

void tearDown(void) {}

static void frame(uint32_t id, uint8_t dlc, const uint8_t *d)
{
    can_frame_t f;
    f.id = id;
    f.dlc = dlc;
    (void)memset(f.data, 0, 8u);
    (void)memcpy(f.data, d, dlc);
    isotp_on_frame(&c, &f);
}

static void test_ut20_single_frame_rx_tx(void)
{
    const uint8_t sf[] = {0x02, 0x10, 0x02}; /* DLC 3: short frames are fine */
    const uint8_t *d;
    size_t n;
    bool fn;
    frame(RX, 3u, sf);
    TEST_ASSERT_TRUE(isotp_rx_ready(&c, &d, &n, &fn));
    TEST_ASSERT_EQUAL_size_t(2u, n);
    TEST_ASSERT_EQUAL_HEX8(0x10u, d[0]);
    TEST_ASSERT_FALSE(fn);
    TEST_ASSERT_FALSE(isotp_rx_ready(&c, &d, &n, &fn)); /* once */
    /* functional request on 0x7DF */
    const uint8_t tp[] = {0x02, 0x3E, 0x80};
    frame(FN, 8u, tp);
    TEST_ASSERT_TRUE(isotp_rx_ready(&c, &d, &n, &fn));
    TEST_ASSERT_TRUE(fn);
    /* other IDs ignored */
    frame(0x7E3u, 3u, sf);
    TEST_ASSERT_FALSE(isotp_rx_ready(&c, &d, &n, &fn));
    /* transmit: DLC 8, padded with 0xCC */
    const uint8_t rsp[] = {0x50, 0x02, 0x00, 0x32, 0x01, 0xF4};
    TEST_ASSERT_EQUAL_INT(0, isotp_send(&c, rsp, sizeof(rsp)));
    TEST_ASSERT_EQUAL_INT(1, nsent);
    TEST_ASSERT_EQUAL_HEX32(TX, sent[0].id);
    TEST_ASSERT_EQUAL_UINT8(8u, sent[0].dlc);
    TEST_ASSERT_EQUAL_HEX8(0x06u, sent[0].data[0]);
    TEST_ASSERT_EQUAL_HEX8(0xCCu, sent[0].data[7]);
    /* malformed SF lengths */
    const uint8_t bad0[] = {0x00, 0x11};
    const uint8_t bad8[] = {0x08, 1, 2, 3, 4, 5, 6, 7};
    const uint8_t badd[] = {0x05, 1, 2};
    frame(RX, 2u, bad0);
    frame(RX, 8u, bad8);
    frame(RX, 3u, badd);
    TEST_ASSERT_FALSE(isotp_rx_ready(&c, &d, &n, &fn));
    TEST_ASSERT_EQUAL_UINT32(3u, c.stats.ignored);
}

static void send_long(uint16_t len, uint8_t first_sn)
{
    uint8_t ff[8] = {(uint8_t)(0x10u | (len >> 8)), (uint8_t)len, 0, 1, 2, 3, 4, 5};
    frame(RX, 8u, ff);
    uint16_t got = 6u;
    uint8_t sn = first_sn;
    while (got < len) {
        uint8_t cf[8];
        cf[0] = (uint8_t)(0x20u | sn);
        for (uint8_t k = 1u; k < 8u; k++) {
            cf[k] = (uint8_t)(got + k - 1u);
        }
        frame(RX, 8u, cf);
        got = (uint16_t)(got + 7u);
        sn = (uint8_t)((sn + 1u) & 0x0Fu);
    }
}

static void test_ut21_multiframe_receive_with_wrap(void)
{
    const uint8_t *d;
    size_t n;
    bool fn;
    send_long(1026u, 1u); /* a full TransferData block: 146 CFs, SN wraps many times */
    TEST_ASSERT_TRUE(isotp_rx_ready(&c, &d, &n, &fn));
    TEST_ASSERT_EQUAL_size_t(1026u, n);
    for (uint16_t i = 0u; i < 1026u; i++) {
        TEST_ASSERT_EQUAL_HEX8((uint8_t)i, d[i]);
    }
    /* one FC, CTS, BS 0, STmin 0 */
    TEST_ASSERT_EQUAL_INT(1, nsent);
    TEST_ASSERT_EQUAL_HEX8(0x30u, sent[0].data[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00u, sent[0].data[1]);
    TEST_ASSERT_EQUAL_HEX8(0x00u, sent[0].data[2]);
    /* with BS = 4 the node sends an FC after every 4 CFs */
    setup(4u, 0u);
    send_long(100u, 1u); /* 14 CFs -> FC after FF, then after CF 4, 8, 12 */
    TEST_ASSERT_TRUE(isotp_rx_ready(&c, &d, &n, &fn));
    TEST_ASSERT_EQUAL_INT(4, nsent);
}

static void test_ut22_send_honours_bs_and_stmin(void)
{
    uint8_t msg[200];
    for (int i = 0; i < 200; i++) {
        msg[i] = (uint8_t)i;
    }
    TEST_ASSERT_EQUAL_INT(0, isotp_send(&c, msg, sizeof(msg)));
    TEST_ASSERT_EQUAL_INT(1, nsent); /* FF only */
    TEST_ASSERT_EQUAL_HEX8(0x10u, sent[0].data[0]);
    TEST_ASSERT_EQUAL_HEX8(200u, sent[0].data[1]);
    TEST_ASSERT_EQUAL_INT(-2, isotp_send(&c, msg, 10u)); /* busy */
    isotp_tick(&c);
    TEST_ASSERT_EQUAL_INT(1, nsent); /* waits for FC */
    const uint8_t fc[] = {0x30, 0x03, 0x05}; /* BS 3, STmin 5 ms */
    frame(RX, 3u, fc);
    isotp_tick(&c);
    TEST_ASSERT_EQUAL_INT(2, nsent); /* one CF, then STmin */
    isotp_tick(&c);
    TEST_ASSERT_EQUAL_INT(2, nsent);
    t_ms += 5u;
    isotp_tick(&c);
    t_ms += 5u;
    isotp_tick(&c);
    TEST_ASSERT_EQUAL_INT(4, nsent); /* block of 3 CFs done */
    t_ms += 50u;
    isotp_tick(&c);
    TEST_ASSERT_EQUAL_INT(4, nsent); /* waits for the next FC */
    TEST_ASSERT_EQUAL_HEX8(0x21u, sent[1].data[0]);
    TEST_ASSERT_EQUAL_HEX8(0x23u, sent[3].data[0]);
    const uint8_t fc0[] = {0x30, 0x00, 0x00}; /* rest in one go */
    frame(RX, 3u, fc0);
    isotp_tick(&c);
    /* 200 = 6 + 28 CFs * 7 - 2: 28 CFs total */
    TEST_ASSERT_EQUAL_INT(1 + 28, nsent);
    TEST_ASSERT_TRUE(isotp_tx_idle(&c));
    TEST_ASSERT_EQUAL_HEX8(0x2Cu, sent[28].data[0]); /* SN 12 after wrapping 15 -> 0 */
    TEST_ASSERT_EQUAL_HEX8(0xCCu, sent[28].data[7]);
    /* FC WAIT extends, FC overflow aborts */
    nsent = 0;
    TEST_ASSERT_EQUAL_INT(0, isotp_send(&c, msg, 50u));
    const uint8_t wait[] = {0x31, 0, 0};
    const uint8_t ovf[] = {0x32, 0, 0};
    frame(RX, 3u, wait);
    frame(RX, 3u, ovf);
    TEST_ASSERT_TRUE(isotp_tx_idle(&c));
    TEST_ASSERT_EQUAL_UINT32(1u, c.stats.tx_aborted);
    TEST_ASSERT_EQUAL_INT(-1, isotp_send(&c, msg, 0u));
}

static void test_ut23_overflow_fc(void)
{
    const uint8_t ff[8] = {0x14, 0x4D, 0, 1, 2, 3, 4, 5}; /* 0x44D = 1101 bytes */
    const uint8_t *d;
    size_t n;
    frame(RX, 8u, ff);
    TEST_ASSERT_EQUAL_INT(1, nsent);
    TEST_ASSERT_EQUAL_HEX8(0x32u, sent[0].data[0]); /* FS = 2 */
    TEST_ASSERT_EQUAL_UINT32(1u, c.stats.rx_overflow);
    TEST_ASSERT_FALSE(isotp_rx_ready(&c, &d, &n, NULL));
    /* exactly 1,100 is accepted */
    nsent = 0;
    send_long(1100u, 1u);
    TEST_ASSERT_TRUE(isotp_rx_ready(&c, &d, &n, NULL));
    TEST_ASSERT_EQUAL_size_t(1100u, n);
}

static void test_ut24_errors_and_timeouts(void)
{
    const uint8_t *d;
    size_t n;
    /* wrong sequence number aborts */
    const uint8_t ff[8] = {0x10, 0x20, 0, 1, 2, 3, 4, 5};
    const uint8_t cf_bad[8] = {0x22, 1, 2, 3, 4, 5, 6, 7};
    frame(RX, 8u, ff);
    frame(RX, 8u, cf_bad);
    TEST_ASSERT_EQUAL_UINT32(1u, c.stats.rx_seq_error);
    TEST_ASSERT_EQUAL_INT(ISOTP_IDLE, c.state);
    /* N_Cr: no CF within 1,000 ms */
    frame(RX, 8u, ff);
    t_ms += 999u;
    isotp_tick(&c);
    TEST_ASSERT_EQUAL_INT(ISOTP_RX_CF, c.state);
    t_ms += 1u;
    isotp_tick(&c);
    TEST_ASSERT_EQUAL_INT(ISOTP_IDLE, c.state);
    TEST_ASSERT_EQUAL_UINT32(1u, c.stats.rx_timeout);
    /* a CF out of the blue is ignored */
    const uint8_t cf1[8] = {0x21, 1, 2, 3, 4, 5, 6, 7};
    frame(RX, 8u, cf1);
    TEST_ASSERT_FALSE(isotp_rx_ready(&c, &d, &n, NULL));
    /* N_Bs: no FC within 1,000 ms after our FF */
    uint8_t msg[20] = {0};
    TEST_ASSERT_EQUAL_INT(0, isotp_send(&c, msg, sizeof(msg)));
    t_ms += 1000u;
    isotp_tick(&c);
    TEST_ASSERT_TRUE(isotp_tx_idle(&c));
    TEST_ASSERT_EQUAL_UINT32(1u, c.stats.tx_timeout);
    /* a new SF during a reception restarts with the SF */
    frame(RX, 8u, ff);
    const uint8_t sf[] = {0x01, 0x3E};
    frame(RX, 2u, sf);
    TEST_ASSERT_TRUE(isotp_rx_ready(&c, &d, &n, NULL));
    TEST_ASSERT_EQUAL_size_t(1u, n);
    /* functional multi-frame is refused */
    frame(FN, 8u, ff);
    TEST_ASSERT_EQUAL_INT(ISOTP_IDLE, c.state);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ut20_single_frame_rx_tx);
    RUN_TEST(test_ut21_multiframe_receive_with_wrap);
    RUN_TEST(test_ut22_send_honours_bs_and_stmin);
    RUN_TEST(test_ut23_overflow_fc);
    RUN_TEST(test_ut24_errors_and_timeouts);
    return UNITY_END();
}
