/*
 * test_boot_dids.c - the bootloader DIDs the application mirrors with repo
 * 2's layouts (shared contract 00-index.md, resolved conflict 1). Regression
 * for M13e: the application answered 22 FD10 with NRC 0x31, which aborted
 * the gateway's update.
 */
#include <string.h>

#include "boot_dids.h"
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

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fd10_says_application);
    RUN_TEST(test_fd01_copies_200_bytes_or_zeros);
    RUN_TEST(test_fd02_is_eight_big_endian_words);
    return UNITY_END();
}
