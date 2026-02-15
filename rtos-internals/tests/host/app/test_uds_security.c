/*
 * test_uds_security.c - the optional SecurityAccess build (FW-UDS-09), the
 * debug-only fault-injection routine 0xF0F0 (TA-REL-01) and the remaining
 * routine and download error paths. Compiled with UDS_ENABLE_SECURITY=1.
 * @verifies FW-UDS-09 TA-REL-01
 */
#include <stdarg.h>
#include <string.h>

#include "fakes.h"
#include "uds.h"
#include "unity.h"

static uds_server_t S;
static uint8_t rsp[512];
static int rlen;
static uint8_t inj_op, inj_task;
static uint32_t inj_arg;
static uint8_t reset_kind;

static int inject(uint8_t op, uint8_t task, uint32_t arg)
{
    if (op > 3u) {
        return -1;
    }
    inj_op = op;
    inj_task = task;
    inj_arg = arg;
    return 0;
}

static void do_reset(uint8_t k) { reset_kind = k; }

void setUp(void)
{
    fakes_reset();
    UB.inject = inject;
    UB.reset = do_reset;
    upd_uds_bind(&UB);
    uds_init(&S, fake_read_did, NULL, &UB.ops);
}
void tearDown(void) {}

static void req(int n, ...)
{
    uint8_t q[32];
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) {
        q[i] = (uint8_t)va_arg(ap, int);
    }
    va_end(ap);
    rlen = uds_handle(&S, q, (uint16_t)n, false, rsp, sizeof rsp, 0);
}

static uint32_t key_for(uint32_t seed) { return (seed ^ 0x5A5AA5A5u) * 0x9E3779B1u; }

static void test_programming_needs_unlock(void)
{
    req(2, 0x10, 0x03);
    req(2, 0x10, 0x02);
    TEST_ASSERT_EQUAL_HEX8(0x33, rsp[2]); /* securityAccessDenied */
    req(2, 0x27, 0x01);
    TEST_ASSERT_EQUAL_INT(6, rlen);
    uint32_t seed = ((uint32_t)rsp[2] << 24) | ((uint32_t)rsp[3] << 16) | ((uint32_t)rsp[4] << 8) | rsp[5];
    uint32_t bad = key_for(seed) ^ 1u;
    req(6, 0x27, 0x02, bad >> 24, (bad >> 16) & 0xFF, (bad >> 8) & 0xFF, bad & 0xFF);
    TEST_ASSERT_EQUAL_HEX8(0x35, rsp[2]); /* invalidKey */
    uint32_t k = key_for(seed);
    req(6, 0x27, 0x02, k >> 24, (k >> 16) & 0xFF, (k >> 8) & 0xFF, k & 0xFF);
    TEST_ASSERT_EQUAL_HEX8(0x67, rsp[0]);
    req(2, 0x10, 0x02);
    TEST_ASSERT_EQUAL_HEX8(0x50, rsp[0]);
    req(3, 0x27, 0x01, 0x00);
    TEST_ASSERT_EQUAL_HEX8(0x13, rsp[2]);
    req(2, 0x27, 0x05);
    TEST_ASSERT_EQUAL_HEX8(0x12, rsp[2]);
}

static void test_fault_injection_routine(void)
{
    req(10, 0x31, 0x01, 0xF0, 0xF0, 1, 3, 0, 0, 0x2E, 0xE0); /* default session */
    TEST_ASSERT_EQUAL_HEX8(0x7F, rsp[2]);
    req(2, 0x10, 0x03);
    req(10, 0x31, 0x01, 0xF0, 0xF0, 1, 3, 0, 0, 0x2E, 0xE0);
    TEST_ASSERT_EQUAL_HEX8(0x71, rsp[0]);
    TEST_ASSERT_EQUAL_UINT8(1, inj_op);
    TEST_ASSERT_EQUAL_UINT8(3, inj_task);
    TEST_ASSERT_EQUAL_UINT32(12000, inj_arg); /* inflate acc_task by 12 ms (T-FI-01) */
    req(6, 0x31, 0x01, 0xF0, 0xF0, 1, 3);
    TEST_ASSERT_EQUAL_HEX8(0x13, rsp[2]);
    req(10, 0x31, 0x01, 0xF0, 0xF0, 9, 3, 0, 0, 0, 0);
    TEST_ASSERT_EQUAL_HEX8(0x31, rsp[2]);
    req(4, 0x31, 0x01, 0x12, 0x34);
    TEST_ASSERT_EQUAL_HEX8(0x31, rsp[2]);
    req(4, 0x31, 0x05, 0xF0, 0xF0);
    TEST_ASSERT_EQUAL_HEX8(0x12, rsp[2]);
    req(4, 0x31, 0x02, 0xF0, 0xF0); /* stop is not supported by the binding */
    TEST_ASSERT_EQUAL_HEX8(0x12, rsp[2]);
}

static void test_reset_callback_and_sequence_errors(void)
{
    UB.ops.reset(UB.ops.ctx, 0x60);
    TEST_ASSERT_EQUAL_UINT8(0x60, reset_kind);
    TEST_ASSERT_TRUE(upd_erase_step(&U) < 0);           /* not erasing */
    TEST_ASSERT_TRUE(upd_transfer_exit(&U) < 0);        /* not receiving */
    uint8_t st;
    TEST_ASSERT_TRUE(upd_check(&U, &st) < 0);           /* nothing received */
    TEST_ASSERT_TRUE(upd_erase_start(&U) < 0);          /* not in programming */
    TEST_ASSERT_EQUAL_STRING("erasing", upd_state_name(UPD_ERASING));
    TEST_ASSERT_EQUAL_STRING("?", upd_state_name((upd_state_t)42));
    req(5, 0x31, 0x01, 0xFF, 0x00, 0x01);               /* extended: wrong session */
    TEST_ASSERT_EQUAL_HEX8(0x7F, rsp[2]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_programming_needs_unlock);
    RUN_TEST(test_fault_injection_routine);
    RUN_TEST(test_reset_callback_and_sequence_errors);
    return UNITY_END();
}
