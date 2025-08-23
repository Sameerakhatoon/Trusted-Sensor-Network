/* SPDX-License-Identifier: Apache-2.0 */
/* UT-LOG-02: zig-zag varints, string truncation, record encoding; and the
 * backup SRAM ring replay with a torn record (the logic behind HIL-LOG-01). */
#include <string.h>

#include "unity.h"

#include "bm_fmt.h"
#include "bm_log.h"
#include "bm_regs.h"
#include "test_support.h"

static uint8_t s_area[0x800];
static uint8_t s_last[BM_LOG_MAX_RECORD];
static size_t s_last_n;
static uint32_t s_sink_calls;

static bm_err_t sink(const uint8_t *rec, size_t len)
{
    memcpy(s_last, rec, len);
    s_last_n = len;
    s_sink_calls++;
    return BM_OK;
}

void setUp(void)
{
    bm_test_reset();
    memset(s_area, 0xA5, sizeof s_area); /* random contents after power-up */
    s_sink_calls = 0;
    bm_log_init(sink, s_area, sizeof s_area);
}

void tearDown(void)
{
}

/* UT-LOG-02: varint and zig-zag round trip. */
static void test_UT_LOG_02_varint(void)
{
    const int32_t vals[] = {0, 1, -1, 63, -64, 64, 127, 128, -129, 300, 0x7FFFFFFF, (int32_t)0x80000000};
    for (size_t i = 0; i < sizeof vals / sizeof vals[0]; i++) {
        uint8_t b[5];
        const size_t n = bm_log_put_varint(b, bm_log_zigzag(vals[i]));
        uint32_t v = 0;
        TEST_ASSERT_EQUAL_size_t(n, bm_log_get_varint(b, n, &v));
        TEST_ASSERT_EQUAL_INT32(vals[i], bm_log_unzigzag(v));
    }
    uint8_t b[5];
    TEST_ASSERT_EQUAL_size_t(1, bm_log_put_varint(b, bm_log_zigzag(-1)));
    TEST_ASSERT_EQUAL_HEX8(0x01, b[0]);
    TEST_ASSERT_EQUAL_size_t(2, bm_log_put_varint(b, 300));
    TEST_ASSERT_EQUAL_HEX8(0xAC, b[0]);
    TEST_ASSERT_EQUAL_HEX8(0x02, b[1]);
    uint32_t v;
    TEST_ASSERT_EQUAL_size_t(0, bm_log_get_varint(b, 1, &v)); /* truncated */
}

/* UT-LOG-02: a record with an int and a long string, string cut at 32. */
static void test_UT_LOG_02_record(void)
{
    const bm_log_arg_t args[2] = {bm_log_arg_i(-5), bm_log_arg_s("0123456789abcdefghijklmnopqrstuvwxyzXYZ")};
    uint8_t out[64];
    const size_t n = bm_log_encode(BM_LOG_WARN, 3, 1000, args, 2, out, sizeof out);
    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_EQUAL_HEX8(0x31, out[0]); /* level 1, module 3 */
    uint32_t tok = 0;
    size_t i = 1 + bm_log_get_varint(&out[1], n - 1, &tok);
    TEST_ASSERT_EQUAL_UINT32(1000, tok);
    TEST_ASSERT_EQUAL(2, out[i++]);
    TEST_ASSERT_EQUAL(BM_LOG_ARG_INT, out[i++]);
    uint32_t zz = 0;
    i += bm_log_get_varint(&out[i], n - i, &zz);
    TEST_ASSERT_EQUAL_INT32(-5, bm_log_unzigzag(zz));
    TEST_ASSERT_EQUAL(BM_LOG_ARG_STR, out[i++]);
    TEST_ASSERT_EQUAL(32, out[i++]);
    TEST_ASSERT_EQUAL_MEMORY("0123456789abcdefghijklmnopqrstuv", &out[i], 32);
    TEST_ASSERT_EQUAL_size_t(i + 32, n);
    /* Does not fit: refused rather than truncated silently. */
    TEST_ASSERT_EQUAL_size_t(0, bm_log_encode(BM_LOG_WARN, 0, 1, args, 2, out, 20));
}

/* The macro path: filtered by run-time level, counted, sent to the sink. */
static void test_UT_LOG_02_emit_and_filter(void)
{
    BM_LOG(BM_LOG_INFO, "value %d and %s", 42, "abc");
    TEST_ASSERT_EQUAL_UINT32(1, s_sink_calls);
    bm_log_set_level(0, BM_LOG_ERROR);
    BM_LOG(BM_LOG_INFO, "filtered %d", 1);
    TEST_ASSERT_EQUAL_UINT32(1, s_sink_calls);
    bm_log_stats_t st;
    bm_log_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(1, st.emitted);
    TEST_ASSERT_EQUAL_UINT32(1, st.filtered);
    bm_log_set_level(0, BM_LOG_LEVEL);
}

static uint32_t s_replayed;
static uint8_t s_first_token;
static void replay_cb(const uint8_t *rec, size_t len, void *ctx)
{
    (void)ctx;
    (void)len;
    if (s_replayed == 0) {
        s_first_token = rec[1];
    }
    s_replayed++;
}

/* Ring: random contents cleared at init; records replay oldest first after
 * wrapping; a torn record is skipped. */
static void test_UT_LOG_02_ring_replay(void)
{
    const bm_log_arg_t a = bm_log_arg_i(7);
    TEST_ASSERT_EQUAL_UINT32(0, bm_log_replay(s_area, sizeof s_area, replay_cb, NULL));
    for (uint32_t t = 1; t <= 40; t++) {
        bm_log_emit(BM_LOG_INFO, 0, t, &a, 1); /* tokens 1..40, 31 slots */
    }
    s_replayed = 0;
    TEST_ASSERT_EQUAL_UINT32(31, bm_log_replay(s_area, sizeof s_area, replay_cb, NULL));
    TEST_ASSERT_EQUAL(10, s_first_token); /* oldest kept is token 10 */
    /* Tear the newest record: corrupt its data without fixing the CRC. */
    for (uint32_t i = 0; i < 31; i++) {
        bm_log_slot_t *sl = (bm_log_slot_t *)(void *)&s_area[16 + i * BM_LOG_SLOT_SIZE];
        if (sl->len != 0 && sl->data[1] == 40) {
            sl->data[1] ^= 0x55;
        }
    }
    s_replayed = 0;
    TEST_ASSERT_EQUAL_UINT32(30, bm_log_replay(s_area, sizeof s_area, replay_cb, NULL));
    /* A re-init keeps the records and continues after the newest. */
    bm_log_init(sink, s_area, sizeof s_area);
    bm_log_emit(BM_LOG_INFO, 0, 41, &a, 1);
    s_replayed = 0;
    TEST_ASSERT_EQUAL_UINT32(30, bm_log_replay(s_area, sizeof s_area, replay_cb, NULL));
    TEST_ASSERT_EQUAL(11, s_first_token);
}

/* ADR-010: the console formatter. */
static void test_UT_LOG_02_console_formatter(void)
{
    char b[64];
    TEST_ASSERT_EQUAL_size_t(25, bm_fmt(b, sizeof b, "%d %u %x %08X %c %s %%", -12, 34U, 0xabU, 0x1fU, 'z', "ok"));
    TEST_ASSERT_EQUAL_STRING("-12 34 ab 0000001F z ok %", b);
    bm_fmt(b, sizeof b, "%5d|%05d", (int32_t)-7, (int32_t)-7);
    TEST_ASSERT_EQUAL_STRING("   -7|-0007", b);
    bm_fmt(b, sizeof b, "%d", (int32_t)0x80000000);
    TEST_ASSERT_EQUAL_STRING("-2147483648", b);
    TEST_ASSERT_EQUAL_size_t(10, bm_fmt(b, 4, "0123456789"));
    TEST_ASSERT_EQUAL_STRING("012", b); /* truncated, NUL-terminated */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_LOG_02_varint);
    RUN_TEST(test_UT_LOG_02_record);
    RUN_TEST(test_UT_LOG_02_emit_and_filter);
    RUN_TEST(test_UT_LOG_02_ring_replay);
    RUN_TEST(test_UT_LOG_02_console_formatter);
    return UNITY_END();
}
