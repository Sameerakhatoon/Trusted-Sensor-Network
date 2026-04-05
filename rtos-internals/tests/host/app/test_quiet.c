/*
 * test_quiet.c - quiet mode (FW-PWR-05), RoutineControl 0xFF02: the request
 * and result formats through the UDS server, the extended-session rule, and
 * the sleep loop's decisions (chunks between IWDG kicks, the timeout, which
 * wake sources end quiet mode).
 * @verifies FW-PWR-05
 */
#include <stdarg.h>
#include <string.h>

#include "can_ids.h"
#include "fakes.h"
#include "quiet.h"
#include "uds.h"
#include "unity.h"

static uds_server_t S;
static quiet_t Q;
static uint8_t rsp[256];
static int rlen;

void setUp(void)
{
    fakes_reset();
    memset(&Q, 0, sizeof Q);
    UB.quiet = &Q;
    uds_init(&S, fake_read_did, NULL, &UB.ops);
}
void tearDown(void) { UB.quiet = NULL; }

static void req(int n, ...)
{
    uint8_t q[16];
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) {
        q[i] = (uint8_t)va_arg(ap, int);
    }
    va_end(ap);
    rlen = uds_handle(&S, q, (uint16_t)n, false, rsp, sizeof rsp, 1000);
}

#define EXPECT(...)                                                                                \
    do {                                                                                           \
        const uint8_t want_[] = {__VA_ARGS__};                                                     \
        TEST_ASSERT_EQUAL_INT((int)sizeof want_, rlen);                                            \
        TEST_ASSERT_EQUAL_HEX8_ARRAY(want_, rsp, sizeof want_);                                    \
    } while (0)

static void test_start_in_extended_session_requests_quiet(void)
{
    req(4 + 2, 0x31, 0x01, 0xFF, 0x02, 0x00, 0x3C);
    EXPECT(0x7F, 0x31, 0x7F); /* default session: not here */
    req(2, 0x10, 0x03);
    req(4 + 2, 0x31, 0x01, 0xFF, 0x02, 0x00, 0x3C);
    EXPECT(0x71, 0x01, 0xFF, 0x02, 0x00);
    uint16_t t = 0;
    TEST_ASSERT_TRUE(quiet_take_request(&Q, &t));
    TEST_ASSERT_EQUAL_UINT16(60, t);
    TEST_ASSERT_FALSE(quiet_take_request(&Q, &t)); /* once */
}

static void test_programming_session_refused(void)
{
    req(2, 0x10, 0x02);
    req(4 + 2, 0x31, 0x01, 0xFF, 0x02, 0x00, 0x05);
    EXPECT(0x7F, 0x31, 0x7F);
}

static void test_lengths_stop_and_results(void)
{
    req(2, 0x10, 0x03);
    req(4 + 1, 0x31, 0x01, 0xFF, 0x02, 0x05);
    EXPECT(0x7F, 0x31, 0x13); /* the timeout is two bytes */
    req(4 + 2, 0x31, 0x01, 0xFF, 0x02, 0x00, 0x00);
    EXPECT(0x71, 0x01, 0xFF, 0x02, 0x00);
    req(4, 0x31, 0x02, 0xFF, 0x02); /* stop cancels the pending start */
    EXPECT(0x71, 0x02, 0xFF, 0x02, QUIET_STATE_AWAKE);
    uint16_t t;
    TEST_ASSERT_FALSE(quiet_take_request(&Q, &t));
    quiet_done(&Q, QUIET_WAKE_CAN, 75500);
    req(4, 0x31, 0x03, 0xFF, 0x02);
    EXPECT(0x71, 0x03, 0xFF, 0x02, QUIET_STATE_AWAKE, QUIET_WAKE_CAN, 0x00, 75);
}

static void test_chunks_and_timeout(void)
{
    TEST_ASSERT_EQUAL_UINT32(QUIET_CHUNK_MS, quiet_next_chunk(0, 0)); /* until woken */
    TEST_ASSERT_EQUAL_UINT32(QUIET_CHUNK_MS, quiet_next_chunk(0, 1000000u));
    TEST_ASSERT_EQUAL_UINT32(QUIET_CHUNK_MS, quiet_next_chunk(5, 0));
    TEST_ASSERT_EQUAL_UINT32(1000, quiet_next_chunk(5, 4000));
    TEST_ASSERT_EQUAL_UINT32(0, quiet_next_chunk(5, 5000));
    TEST_ASSERT_EQUAL_UINT32(0, quiet_next_chunk(5, 5004)); /* a calendar step over */
    /* the chunk stays below half the IWDG timeout at the fastest LSI (5.5 s) */
    TEST_ASSERT_LESS_THAN_UINT32(2750u, QUIET_CHUNK_MS + 1u);
}

static void test_wake_reasons(void)
{
    TEST_ASSERT_EQUAL(QUIET_WAKE_NONE, quiet_wake_reason(QUIET_SRC_RTC)); /* sleep on */
    TEST_ASSERT_EQUAL(QUIET_WAKE_NONE, quiet_wake_reason(0));
    TEST_ASSERT_EQUAL(QUIET_WAKE_CAN, quiet_wake_reason(QUIET_SRC_CAN | QUIET_SRC_RTC));
    TEST_ASSERT_EQUAL(QUIET_WAKE_MOTION, quiet_wake_reason(QUIET_SRC_MOTION));
    TEST_ASSERT_EQUAL(QUIET_WAKE_UART, quiet_wake_reason(QUIET_SRC_UART));
    /* the bits are repo 1's BM_WAKE_* values */
    TEST_ASSERT_EQUAL_HEX32(1u << 5, QUIET_SRC_CAN);
    TEST_ASSERT_EQUAL_HEX32(1u << 1, QUIET_SRC_MOTION);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_start_in_extended_session_requests_quiet);
    RUN_TEST(test_programming_session_refused);
    RUN_TEST(test_lengths_stop_and_results);
    RUN_TEST(test_chunks_and_timeout);
    RUN_TEST(test_wake_reasons);
    return UNITY_END();
}
