/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-01 COBS encode and decode (SB-UART-02, SB-UART-03)
 * UT-02 CRC-32 against zlib vectors (SB-UART-02, SB-META-01)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cobs.h"
#include "crc32.h"
#include "test_util.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void roundtrip(const uint8_t *in, size_t len)
{
    static uint8_t enc[2200];
    static uint8_t dec[2200];
    size_t dlen = 0u;
    size_t elen = cobs_encode(in, len, enc, sizeof(enc));
    TEST_ASSERT_TRUE(elen > 0u);
    TEST_ASSERT_TRUE(elen <= COBS_MAX_ENCODED(len));
    for (size_t i = 0u; i < elen; i++) {
        TEST_ASSERT_NOT_EQUAL_UINT8(0u, enc[i]); /* no zero survives encoding */
    }
    TEST_ASSERT_EQUAL_INT(COBS_OK, cobs_decode(enc, elen, dec, sizeof(dec), &dlen));
    TEST_ASSERT_EQUAL_size_t(len, dlen);
    if (len > 0u) {
        TEST_ASSERT_EQUAL_MEMORY(in, dec, len);
    }
}

static void test_ut01_cobs_sizes(void)
{
    static uint8_t buf[1040];
    static const size_t sizes[] = {0u, 1u, 253u, 254u, 255u, 256u, 508u, 1040u};
    for (size_t s = 0u; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        for (size_t i = 0u; i < sizes[s]; i++) {
            buf[i] = (uint8_t)(1u + (i % 255u)); /* no zeros */
        }
        roundtrip(buf, sizes[s]);
        (void)memset(buf, 0, sizes[s]); /* all zeros */
        roundtrip(buf, sizes[s]);
        for (size_t i = 0u; i < sizes[s]; i++) {
            buf[i] = (uint8_t)tu_rand(); /* mixed */
        }
        roundtrip(buf, sizes[s]);
    }
}

static void test_ut01_cobs_known_encodings(void)
{
    /* Examples worked by hand from the COBS paper's rules. */
    uint8_t out[16];
    static const uint8_t in1[] = {0x00};
    static const uint8_t ex1[] = {0x01, 0x01};
    static const uint8_t in2[] = {0x11, 0x22, 0x00, 0x33};
    static const uint8_t ex2[] = {0x03, 0x11, 0x22, 0x02, 0x33};
    static const uint8_t ex0[] = {0x01};
    TEST_ASSERT_EQUAL_size_t(1u, cobs_encode(NULL, 0u, out, sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(ex0, out, 1u);
    TEST_ASSERT_EQUAL_size_t(2u, cobs_encode(in1, 1u, out, sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(ex1, out, 2u);
    TEST_ASSERT_EQUAL_size_t(5u, cobs_encode(in2, 4u, out, sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(ex2, out, 5u);
}

static void test_ut01_cobs_254_run_has_no_trailing_block(void)
{
    uint8_t in[254];
    uint8_t out[300];
    (void)memset(in, 0x42, sizeof(in));
    size_t n = cobs_encode(in, sizeof(in), out, sizeof(out));
    TEST_ASSERT_EQUAL_size_t(255u, n);
    TEST_ASSERT_EQUAL_HEX8(0xFFu, out[0]);
}

static void test_ut01_cobs_decoder_rejects(void)
{
    uint8_t out[16];
    size_t n = 0u;
    static const uint8_t zero_inside[] = {0x03, 0x11, 0x00};
    static const uint8_t code_past_end[] = {0x05, 0x11, 0x22};
    static const uint8_t ok[] = {0x03, 0x11, 0x22};
    TEST_ASSERT_EQUAL_INT(COBS_ERR_ZERO, cobs_decode(zero_inside, 3u, out, sizeof(out), &n));
    TEST_ASSERT_EQUAL_INT(COBS_ERR_CODE, cobs_decode(code_past_end, 3u, out, sizeof(out), &n));
    TEST_ASSERT_EQUAL_INT(COBS_ERR_SPACE, cobs_decode(ok, 3u, out, 1u, &n));
    /* Encoder overflow is reported as 0. */
    TEST_ASSERT_EQUAL_size_t(0u, cobs_encode(ok, 3u, out, 2u));
}

static void test_ut02_crc32_zlib_vectors(void)
{
    char *txt = tu_read_file(TSN_VECTOR_DIR "/crc32.txt", NULL);
    TEST_ASSERT_NOT_NULL(txt);
    static uint8_t data[400];
    int count = 0;
    char *save = NULL;
    for (char *ln = strtok_r(txt, "\n", &save); ln != NULL; ln = strtok_r(NULL, "\n", &save)) {
        if (ln[0] == '#') {
            continue;
        }
        char hex[1000];
        unsigned int want = 0u;
        TEST_ASSERT_EQUAL_INT(2, sscanf(ln, "%999s %x", hex, &want));
        long n = (strcmp(hex, "-") == 0) ? 0 : tu_unhex(hex, data, sizeof(data));
        TEST_ASSERT_TRUE(n >= 0);
        TEST_ASSERT_EQUAL_HEX32(want, crc32(data, (size_t)n));
        count++;
    }
    free(txt);
    TEST_ASSERT_EQUAL_INT(66, count);
    /* Check value of CRC-32/ISO-HDLC from the catalogue of CRC parameters. */
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, crc32((const uint8_t *)"123456789", 9u));
}

static void test_ut02_crc32_incremental(void)
{
    const uint8_t *s = (const uint8_t *)"The quick brown fox jumps over the lazy dog";
    uint32_t c = crc32_update(CRC32_INIT, s, 10u);
    c = crc32_update(c, s + 10, 33u);
    TEST_ASSERT_EQUAL_HEX32(crc32(s, 43u), ~c);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ut01_cobs_sizes);
    RUN_TEST(test_ut01_cobs_known_encodings);
    RUN_TEST(test_ut01_cobs_254_run_has_no_trailing_block);
    RUN_TEST(test_ut01_cobs_decoder_rejects);
    RUN_TEST(test_ut02_crc32_zlib_vectors);
    RUN_TEST(test_ut02_crc32_incremental);
    return UNITY_END();
}
