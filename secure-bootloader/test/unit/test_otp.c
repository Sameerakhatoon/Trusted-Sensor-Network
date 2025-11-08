/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-17 OTP thermometer: count, torn-byte repair, idempotent raise (SB-CTR-05)
 * UT-18 OTP saturation: capacity reached, flash stays authoritative (SB-CTR-05)
 * UT-19 OTP tamper: locked block, gaps (SB-CTR-06)
 * The dev-profile stub half of SB-CTR-07 is checked by CI-02 on the
 * firmware symbol table and by test_otp_stub.c.
 */
#include "flashsim.h"
#include "otp_counter.h"
#include "tsn_layout.h"
#include "unity.h"

void setUp(void)
{
    flashsim_reset();
    otp_ctr_init(flashsim_otp_if());
}

void tearDown(void) {}

static void test_ut17_count_and_raise(void)
{
    bool t = true;
    TEST_ASSERT_EQUAL_UINT32(0u, otp_ctr_read(OTP_CTR_APP, &t));
    TEST_ASSERT_FALSE(t);
    TEST_ASSERT_EQUAL_INT(OTP_CTR_OK, otp_ctr_raise_to(OTP_CTR_APP, 5u));
    TEST_ASSERT_EQUAL_UINT32(5u, otp_ctr_read(OTP_CTR_APP, &t));
    TEST_ASSERT_FALSE(t);
    uint32_t ops = flashsim_ops();
    TEST_ASSERT_EQUAL_INT(OTP_CTR_OK, otp_ctr_raise_to(OTP_CTR_APP, 5u)); /* idempotent */
    TEST_ASSERT_EQUAL_INT(OTP_CTR_OK, otp_ctr_raise_to(OTP_CTR_APP, 3u)); /* never lowers */
    TEST_ASSERT_EQUAL_UINT32(ops, flashsim_ops());
    TEST_ASSERT_EQUAL_UINT32(5u, otp_ctr_read(OTP_CTR_APP, NULL));
    /* Counters are independent regions. */
    TEST_ASSERT_EQUAL_UINT32(0u, otp_ctr_read(OTP_CTR_GOLDEN, NULL));
    TEST_ASSERT_EQUAL_INT(OTP_CTR_OK, otp_ctr_raise_to(OTP_CTR_KEYSERIAL, 2u));
    TEST_ASSERT_EQUAL_UINT32(2u, otp_ctr_read(OTP_CTR_KEYSERIAL, NULL));
    TEST_ASSERT_EQUAL_HEX8(0x00u, *flashsim_ptr(TSN_OTP_BASE + 5u * 32u + 1u));
}

static void test_ut17_torn_byte_counts_and_is_repaired(void)
{
    /* A cut in the middle of the third byte program leaves e.g. 0x7F. */
    flashsim_clear_ops();
    flashsim_arm_cut(2u, FS_CUT_TORN, 3u);
    TEST_ASSERT_EQUAL_INT(OTP_CTR_ERR, otp_ctr_raise_to(OTP_CTR_APP, 3u));
    flashsim_power_on();
    uint8_t third = *flashsim_ptr(TSN_OTP_BASE + 2u);
    if (third != 0xFFu) {
        /* any partially programmed byte counts upward */
        TEST_ASSERT_EQUAL_UINT32(3u, otp_ctr_read(OTP_CTR_APP, NULL));
    } else {
        TEST_ASSERT_EQUAL_UINT32(2u, otp_ctr_read(OTP_CTR_APP, NULL));
    }
    /* Raising again completes the byte to 0x00. */
    TEST_ASSERT_EQUAL_INT(OTP_CTR_OK, otp_ctr_raise_to(OTP_CTR_APP, 3u));
    TEST_ASSERT_EQUAL_HEX8(0x00u, *flashsim_ptr(TSN_OTP_BASE + 2u));
    /* Explicit 0x7F pattern. */
    flashsim_reset();
    *flashsim_ptr(TSN_OTP_BASE + 0u) = 0x00u;
    *flashsim_ptr(TSN_OTP_BASE + 1u) = 0x7Fu;
    TEST_ASSERT_EQUAL_UINT32(2u, otp_ctr_read(OTP_CTR_APP, NULL));
    TEST_ASSERT_EQUAL_INT(OTP_CTR_OK, otp_ctr_raise_to(OTP_CTR_APP, 2u));
    TEST_ASSERT_EQUAL_HEX8(0x00u, *flashsim_ptr(TSN_OTP_BASE + 1u));
}

static void test_ut18_saturation(void)
{
    TEST_ASSERT_EQUAL_UINT32(128u, otp_ctr_capacity(OTP_CTR_APP));
    TEST_ASSERT_EQUAL_UINT32(32u, otp_ctr_capacity(OTP_CTR_GOLDEN));
    TEST_ASSERT_EQUAL_INT(OTP_CTR_SATURATED, otp_ctr_raise_to(OTP_CTR_GOLDEN, 40u));
    TEST_ASSERT_EQUAL_UINT32(32u, otp_ctr_read(OTP_CTR_GOLDEN, NULL));
    /* Block 5 (key serial) untouched by the saturated golden counter. */
    TEST_ASSERT_EQUAL_UINT32(0u, otp_ctr_read(OTP_CTR_KEYSERIAL, NULL));
    TEST_ASSERT_EQUAL_INT(OTP_CTR_SATURATED, otp_ctr_raise_to(OTP_CTR_APP, 200u));
    TEST_ASSERT_EQUAL_UINT32(128u, otp_ctr_read(OTP_CTR_APP, NULL));
}

static void test_ut19_tamper_lock_and_gap(void)
{
    bool t = false;
    /* AT-4 writes a lock byte: reads stay valid, tamper is reported, and
     * programming the locked block fails. */
    *flashsim_ptr(TSN_OTP_LOCK_BASE + 4u) = 0x00u;
    TEST_ASSERT_EQUAL_UINT32(0u, otp_ctr_read(OTP_CTR_GOLDEN, &t));
    TEST_ASSERT_TRUE(t);
    TEST_ASSERT_EQUAL_INT(OTP_CTR_ERR, otp_ctr_raise_to(OTP_CTR_GOLDEN, 1u));
    (void)otp_ctr_read(OTP_CTR_APP, &t);
    TEST_ASSERT_FALSE(t);
    /* A gap (byte 6 programmed with 0..5 blank) errs upward and is flagged. */
    *flashsim_ptr(TSN_OTP_BASE + 6u) = 0x00u;
    TEST_ASSERT_EQUAL_UINT32(7u, otp_ctr_read(OTP_CTR_APP, &t));
    TEST_ASSERT_TRUE(t);
}

static void test_rootrev_bitmask(void)
{
    TEST_ASSERT_EQUAL_UINT32(0u, otp_ctr_read(OTP_CTR_ROOTREV, NULL));
    TEST_ASSERT_EQUAL_INT(OTP_CTR_OK, otp_ctr_raise_to(OTP_CTR_ROOTREV, 0x1u));
    TEST_ASSERT_EQUAL_UINT32(0x1u, otp_ctr_read(OTP_CTR_ROOTREV, NULL));
    TEST_ASSERT_EQUAL_INT(OTP_CTR_OK, otp_ctr_raise_to(OTP_CTR_ROOTREV, 0x2u));
    TEST_ASSERT_EQUAL_UINT32(0x3u, otp_ctr_read(OTP_CTR_ROOTREV, NULL)); /* only grows */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ut17_count_and_raise);
    RUN_TEST(test_ut17_torn_byte_counts_and_is_repaired);
    RUN_TEST(test_ut18_saturation);
    RUN_TEST(test_ut19_tamper_lock_and_gap);
    RUN_TEST(test_rootrev_bitmask);
    return UNITY_END();
}
