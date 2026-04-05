/*
 * test_boot_dids.c - the bootloader DIDs the application mirrors with repo
 * 2's layouts (shared contract 00-index.md, resolved conflict 1). Regression
 * for M13e: the application answered 22 FD10 with NRC 0x31, which aborted
 * the gateway's update.
 */
#include <string.h>

#include "boot_dids.h"
#include "crash_ext.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_fd10_says_application(void)
{
    uint8_t o[4] = {0xEE, 0xEE, 0xEE, 0xEE};
    TEST_ASSERT_EQUAL_INT(1, boot_did_fd10(o, sizeof o));
    TEST_ASSERT_EQUAL_HEX8(0x00, o[0]); /* the bootloader answers 0x01 or 0x02 */
    TEST_ASSERT_EQUAL_HEX8(0xEE, o[1]);
    TEST_ASSERT_EQUAL_INT(-1, boot_did_fd10(o, 0));
}

static void test_fd01_copies_200_bytes_or_zeros(void)
{
    uint8_t share[268], o[256];
    for (unsigned i = 0; i < sizeof share; i++) {
        share[i] = (uint8_t)(i * 7u + 1u);
    }
    memset(o, 0xEE, sizeof o);
    TEST_ASSERT_EQUAL_INT(200, boot_did_fd01(share, o, sizeof o));
    TEST_ASSERT_EQUAL_MEMORY(share, o, 200);
    TEST_ASSERT_EQUAL_HEX8(0xEE, o[200]);
    TEST_ASSERT_EQUAL_INT(200, boot_did_fd01(NULL, o, sizeof o));
    for (unsigned i = 0; i < 200u; i++) {
        TEST_ASSERT_EQUAL_HEX8(0, o[i]);
    }
    TEST_ASSERT_EQUAL_INT(-1, boot_did_fd01(share, o, 199));
}

static void test_fd02_is_eight_big_endian_words(void)
{
    const boot_fd02_t v = {0x01020304u, 5, 6, 7, 8, 0, 9, 0xA0B0C0D0u};
    uint8_t o[32];
    TEST_ASSERT_EQUAL_INT(32, boot_did_fd02(&v, o, sizeof o));
    const uint8_t want[32] = {1, 2, 3, 4, 0, 0, 0, 5, 0, 0, 0, 6, 0, 0, 0, 7,
                              0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 0, 9, 0xA0, 0xB0, 0xC0, 0xD0};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, o, 32);
    TEST_ASSERT_EQUAL_INT(-1, boot_did_fd02(&v, o, 31));
}

static void test_fd23_without_and_with_a_record(void)
{
    uint8_t ext[CRASH_EXT_SIZE], rec[416], o[600];
    memset(ext, 0xE1, sizeof ext);
    for (unsigned i = 0; i < sizeof rec; i++) {
        rec[i] = (uint8_t)i;
    }
    /* no record: always answered (M13e round 9 found NRC 0x31) */
    TEST_ASSERT_EQUAL_INT(4, crash_did_fd23(NULL, ext, false, o, sizeof o));
    const uint8_t empty[4] = {2, 0, 0, 0};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(empty, o, 4);
    TEST_ASSERT_EQUAL_INT(4, crash_did_fd23(NULL, ext, true, o, sizeof o));
    TEST_ASSERT_EQUAL_HEX8(0x02, o[1]); /* read before */
    /* a record: layout 2, all 416 bytes of repo 1's record and the
     * extension, 548 in all */
    TEST_ASSERT_EQUAL_INT(548, crash_did_fd23(rec, ext, false, o, sizeof o));
    TEST_ASSERT_EQUAL_HEX8(0x02, o[0]);
    TEST_ASSERT_EQUAL_HEX8(0x01, o[1]);
    TEST_ASSERT_EQUAL_HEX8(416 & 0xFF, o[2]); /* L, little-endian */
    TEST_ASSERT_EQUAL_HEX8(416 >> 8, o[3]);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(rec, &o[4], 416);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(ext, &o[420], CRASH_EXT_SIZE);
    TEST_ASSERT_EQUAL_INT(-1, crash_did_fd23(rec, ext, false, o, 547));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fd10_says_application);
    RUN_TEST(test_fd01_copies_200_bytes_or_zeros);
    RUN_TEST(test_fd02_is_eight_big_endian_words);
    RUN_TEST(test_fd23_without_and_with_a_record);
    return UNITY_END();
}
