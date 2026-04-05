/*
 * test_boot_share.c - repo 2's boot share as the node reads it, and the
 * reset-cause decoding (regression: under the bootloader RCC_CSR is already
 * cleared, so NODE_STATUS reported reset cause 31, unknown).
 */
#include <string.h>

#include "boot_share.h"
#include "can_ids.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

/* zlib CRC-32, bitwise, as repo 2's lib/transport/crc32.c computes it. */
static uint32_t crc32_ref(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return ~c;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* A share as repo 2's bootloader leaves it after a software reset into a
 * trial of slot B (layout of its bl_boot_share_t, version 1). */
static void make_share(uint8_t s[BOOT_SHARE_SIZE])
{
    memset(s, 0, BOOT_SHARE_SIZE);
    put32(s, BOOT_SHARE_MAGIC);
    s[4] = 1;
    s[6] = (uint8_t)BOOT_SHARE_SIZE;
    s[7] = (uint8_t)(BOOT_SHARE_SIZE >> 8);
    put32(s + 8, 0x00010000u);
    s[12] = 2;    /* TRIAL */
    s[13] = 1;    /* slot B */
    s[14] = 1;
    s[15] = BSHR_RESET_SOFTWARE; /* decoded by repo 2 (contract v0.2.0) */
    put32(s + 20, 0x00020000u);
    put32(s + 44, 0x20u);
    s[49] = 0x14; /* csr_flags: SFTRSTF | PINRSTF, RCC_CSR >> 24 */
    put32(s + BOOT_SHARE_SIZE - 4u, crc32_ref(s, BOOT_SHARE_SIZE - 4u));
}

static void test_valid_share_parsed(void)
{
    uint8_t s[BOOT_SHARE_SIZE];
    make_share(s);
    boot_share_t b;
    TEST_ASSERT_TRUE(boot_share_parse(s, crc32_ref, &b));
    TEST_ASSERT_EQUAL_UINT8(2, b.boot_mode);
    TEST_ASSERT_EQUAL_UINT8(1, b.boot_slot);
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_SOFTWARE, b.reset_cause);
    TEST_ASSERT_EQUAL_HEX8(0x14, b.csr_flags);
    TEST_ASSERT_EQUAL_HEX32(0x00020000u, b.img_version);
    /* the 31 regression: the cause comes from the share, decoded */
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_SOFTWARE, reset_cause_from_bshr(b.reset_cause));
    /* and the raw flags agree with it */
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_SOFTWARE, reset_cause_from_csr((uint32_t)b.csr_flags << 24));
}

/* Every bm_reset_cause_t value onto the CAN contract's encoding (v0.1.0). */
static void test_every_bshr_value_maps_to_the_contract(void)
{
    static const uint8_t want[] = {
        RESET_CAUSE_UNKNOWN,   RESET_CAUSE_POWER_ON, RESET_CAUSE_BROWN_OUT,
        RESET_CAUSE_IWDG,      RESET_CAUSE_WWDG,     RESET_CAUSE_LOW_POWER,
        RESET_CAUSE_SOFTWARE,  RESET_CAUSE_PIN,      RESET_CAUSE_LOW_POWER, /* standby wake */
    };
    for (unsigned v = 0; v < sizeof want; v++) {
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(want[v], reset_cause_from_bshr((uint8_t)v), "bshr value");
    }
    for (unsigned v = sizeof want; v < 256u; v++) {
        TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_UNKNOWN, reset_cause_from_bshr((uint8_t)v));
    }
    TEST_ASSERT_EQUAL_UINT8(0, RESET_CAUSE_POWER_ON); /* the contract's wire values */
    TEST_ASSERT_EQUAL_UINT8(31, RESET_CAUSE_UNKNOWN);
}

static void test_damaged_share_refused(void)
{
    uint8_t s[BOOT_SHARE_SIZE];
    boot_share_t b;
    make_share(s);
    s[15] ^= 0x20u; /* CRC no longer matches */
    TEST_ASSERT_FALSE(boot_share_parse(s, crc32_ref, &b));
    make_share(s);
    s[0] = 0; /* no bootloader ran: RAM holds anything */
    TEST_ASSERT_FALSE(boot_share_parse(s, crc32_ref, &b));
    make_share(s);
    s[4] = 2; /* unknown version */
    TEST_ASSERT_FALSE(boot_share_parse(s, crc32_ref, &b));
}

static void test_reset_cause_priority(void)
{
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_UNKNOWN, reset_cause_from_csr(0));
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_POWER_ON, reset_cause_from_csr(0x0E000000u)); /* POR+PIN+BOR */
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_PIN, reset_cause_from_csr(0x04000000u));
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_IWDG, reset_cause_from_csr(0x24000000u));
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_WWDG, reset_cause_from_csr(0x44000000u));
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_SOFTWARE, reset_cause_from_csr(0x14000000u));
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_BROWN_OUT, reset_cause_from_csr(0x06000000u));
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_LOW_POWER, reset_cause_from_csr(0x84000000u));
    /* repo 1's priority: power-on over a watchdog flag left from before */
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_POWER_ON, reset_cause_from_csr(0x28000000u));
    TEST_ASSERT_EQUAL_UINT8(RESET_CAUSE_BROWN_OUT, reset_cause_from_csr(0x22000000u));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_valid_share_parsed);
    RUN_TEST(test_damaged_share_refused);
    RUN_TEST(test_every_bshr_value_maps_to_the_contract);
    RUN_TEST(test_reset_cause_priority);
    return UNITY_END();
}
