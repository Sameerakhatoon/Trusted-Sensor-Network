/* SPDX-License-Identifier: Apache-2.0 */
/* UT-COBS-01, UT-COBS-02, UT-CRC-01, UT-CRC-02. */
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "bm_cobs.h"
#include "bm_crc.h"
#include "bm_crc32.h"
#include "bm_regs.h"
#include "test_support.h"

void setUp(void)
{
    bm_test_reset();
}

void tearDown(void)
{
}

static void roundtrip(const uint8_t *in, size_t n, const uint8_t *expect, size_t expect_n)
{
    uint8_t enc[600];
    uint8_t dec[600];
    size_t dn = 0;
    const size_t en = bm_cobs_encode(in, n, enc, sizeof enc);
    TEST_ASSERT_TRUE(en > 0);
    TEST_ASSERT_TRUE(en <= BM_COBS_MAX_ENCODED(n));
    TEST_ASSERT_NULL(memchr(enc, 0, en));
    if (expect != NULL) {
        TEST_ASSERT_EQUAL_size_t(expect_n, en);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expect, enc, en);
    }
    TEST_ASSERT_EQUAL(BM_OK, bm_cobs_decode(enc, en, dec, sizeof dec, &dn));
    TEST_ASSERT_EQUAL_size_t(n, dn);
    if (n > 0) {
        TEST_ASSERT_EQUAL_UINT8_ARRAY(in, dec, n);
    }
}

/* UT-COBS-01: the examples from Cheshire and Baker, and edge cases. */
static void test_UT_COBS_01_examples(void)
{
    const uint8_t e1[] = {0x01};
    roundtrip(NULL, 0, e1, 1);
    const uint8_t a2[] = {0x00};
    const uint8_t e2[] = {0x01, 0x01};
    roundtrip(a2, 1, e2, 2);
    const uint8_t a3[] = {0x00, 0x00};
    const uint8_t e3[] = {0x01, 0x01, 0x01};
    roundtrip(a3, 2, e3, 3);
    const uint8_t a4[] = {0x11, 0x22, 0x00, 0x33};
    const uint8_t e4[] = {0x03, 0x11, 0x22, 0x02, 0x33};
    roundtrip(a4, 4, e4, 5);
    const uint8_t a5[] = {0x11, 0x22, 0x33, 0x44};
    const uint8_t e5[] = {0x05, 0x11, 0x22, 0x33, 0x44};
    roundtrip(a5, 4, e5, 5);
    const uint8_t a6[] = {0x11, 0x00, 0x00, 0x00};
    const uint8_t e6[] = {0x02, 0x11, 0x01, 0x01, 0x01};
    roundtrip(a6, 4, e6, 5);

    uint8_t big[300];
    for (size_t i = 0; i < sizeof big; i++) {
        big[i] = (uint8_t)((i % 255U) + 1U);
    }
    roundtrip(big, 254, NULL, 0); /* exactly one full block */
    uint8_t enc[600];
    TEST_ASSERT_EQUAL_size_t(256, bm_cobs_encode(big, 254, enc, sizeof enc));
    TEST_ASSERT_EQUAL_HEX8(0xFF, enc[0]);
    roundtrip(big, 255, NULL, 0);
    TEST_ASSERT_EQUAL_size_t(257, bm_cobs_encode(big, 255, enc, sizeof enc));
    roundtrip(big, 264, NULL, 0);
    uint8_t zeros[264] = {0};
    roundtrip(zeros, sizeof zeros, NULL, 0);
    /* Too small an output buffer is refused. */
    TEST_ASSERT_EQUAL_size_t(0, bm_cobs_encode(big, 254, enc, 255));
}

/* UT-COBS-02: malformed input is rejected without out-of-bounds access. */
static void test_UT_COBS_02_malformed(void)
{
    uint8_t out[16];
    size_t n = 0;
    const uint8_t zero_inside[] = {0x03, 0x11, 0x00};
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_cobs_decode(zero_inside, 3, out, sizeof out, &n));
    const uint8_t truncated[] = {0x05, 0x11, 0x22};
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_cobs_decode(truncated, 3, out, sizeof out, &n));
    const uint8_t lead_zero[] = {0x00};
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_cobs_decode(lead_zero, 1, out, sizeof out, &n));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_cobs_decode(lead_zero, 0, out, sizeof out, &n));
    const uint8_t long_ok[] = {0x06, 1, 2, 3, 4, 5};
    TEST_ASSERT_EQUAL(BM_ERR_NOSPACE, bm_cobs_decode(long_ok, 6, out, 3, &n));
}

/* Independent bitwise reference for CRC-32/ISO-HDLC. */
static uint32_t ref_crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFUL;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int b = 0; b < 8; b++) {
            c = (c & 1U) ? ((c >> 1) ^ 0xEDB88320UL) : (c >> 1);
        }
    }
    return ~c;
}

/* UT-CRC-01: check value and 10,000 random buffers against the reference. */
static void test_UT_CRC_01_iso_hdlc(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926UL, bm_crc32(0, "123456789", 9));
    TEST_ASSERT_EQUAL_HEX32(0, bm_crc32(0, NULL, 0));
    /* Chaining like zlib.crc32(b, crc(a)). */
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926UL, bm_crc32(bm_crc32(0, "1234", 4), "56789", 5));
    srand(1234);
    uint8_t buf[300];
    for (int i = 0; i < 10000; i++) {
        const size_t n = (size_t)(rand() % (int)sizeof buf);
        for (size_t k = 0; k < n; k++) {
            buf[k] = (uint8_t)rand();
        }
        TEST_ASSERT_EQUAL_HEX32(ref_crc32(buf, n), bm_crc32(0, buf, n));
    }
    TEST_ASSERT_EQUAL_HEX8(0xF4, bm_crc8(0, "123456789", 9)); /* CRC-8/SMBUS check */
}

/* A fake of the STM32F4 CRC unit: DR reset to all ones by CR.RESET, each
 * written word processed MSB first with polynomial 0x04C11DB7. */
static uint32_t s_unit;
static void crc_hook(uint32_t addr, uint32_t value)
{
    bm_test_basic_write_hook(addr, value);
    if (addr == BM_CRC_BASE + 0x08U && (value & 1U)) {
        s_unit = 0xFFFFFFFFUL;
        bm_fake_put(BM_CRC_BASE, s_unit);
    } else if (addr == BM_CRC_BASE) {
        uint32_t c = s_unit ^ value;
        for (int b = 0; b < 32; b++) {
            c = (c & 0x80000000UL) ? ((c << 1) ^ 0x04C11DB7UL) : (c << 1);
        }
        s_unit = c;
        bm_fake_put(BM_CRC_BASE, s_unit);
    }
}

/* UT-CRC-02: CRC-32/MPEG-2 check value in software and through the unit. */
static void test_UT_CRC_02_mpeg2(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x0376E6E7UL, bm_crc32_mpeg2(BM_CRC32_MPEG2_INIT, "123456789", 9));
    bm_fake_set_write_hook(crc_hook);
    uint32_t out = 0;
    TEST_ASSERT_EQUAL(BM_OK, bm_crc_hw_bytes_be((const uint8_t *)"123456789", 9, &out));
    TEST_ASSERT_EQUAL_HEX32(0x0376E6E7UL, out);
    TEST_ASSERT_EQUAL(BM_OK, bm_crc_hw_bytes_be((const uint8_t *)"12345678", 8, &out));
    TEST_ASSERT_EQUAL_HEX32(bm_crc32_mpeg2(BM_CRC32_MPEG2_INIT, "12345678", 8), out);
    const uint32_t w[2] = {0x31323334UL, 0x35363738UL};
    TEST_ASSERT_EQUAL(BM_OK, bm_crc_hw(w, 2, &out));
    TEST_ASSERT_EQUAL_HEX32(bm_crc32_mpeg2(BM_CRC32_MPEG2_INIT, "12345678", 8), out);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_crc_hw(NULL, 1, &out));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_COBS_01_examples);
    RUN_TEST(test_UT_COBS_02_malformed);
    RUN_TEST(test_UT_CRC_01_iso_hdlc);
    RUN_TEST(test_UT_CRC_02_mpeg2);
    return UNITY_END();
}
