/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-43: measured boot, the aggregate computation, the event log encoding
 * and the CRC of the boot share (SB-MEAS-01, SB-MEAS-02).
 */
#include <stddef.h>
#include <string.h>

#include "boot_share.h"
#include "crc32.h"
#include "sha256.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_ut43_aggregate_is_pcr_extend(void)
{
    bl_boot_share_t s;
    uint8_t d[5][32];
    uint8_t agg[32];
    uint8_t buf[64];
    measure_begin(&s);
    (void)memset(agg, 0, sizeof(agg));
    for (uint8_t i = 0u; i < 5u; i++) {
        (void)memset(d[i], 0x11 * (i + 1), 32u);
        measure_add(&s, (uint8_t)(i + 1u), d[i]);
        (void)memcpy(buf, agg, 32u);
        (void)memcpy(&buf[32], d[i], 32u);
        sha256(buf, 64u, agg);
    }
    TEST_ASSERT_EQUAL_UINT8(5u, s.n_events);
    TEST_ASSERT_EQUAL_MEMORY(agg, s.aggregate, 32u);
    TEST_ASSERT_EQUAL_UINT8(BSHR_EV_KEYCERT, s.event[4].type);
    measure_add(&s, 9u, d[0]); /* a sixth event is dropped */
    TEST_ASSERT_EQUAL_UINT8(5u, s.n_events);
    TEST_ASSERT_EQUAL_MEMORY(agg, s.aggregate, 32u);
}

static void test_ut43_seal_and_check(void)
{
    bl_boot_share_t s;
    uint8_t d[32];
    (void)memset(d, 0xA5, sizeof(d));
    measure_begin(&s);
    measure_add(&s, BSHR_EV_IMAGE, d);
    s.boot_mode = 2u;
    measure_seal(&s);
    TEST_ASSERT_EQUAL_HEX32(BSHR_MAGIC, s.magic);
    TEST_ASSERT_EQUAL_UINT16(sizeof(bl_boot_share_t), s.size);
    TEST_ASSERT_EQUAL_HEX32(crc32((const uint8_t *)&s, offsetof(bl_boot_share_t, crc32)), s.crc32);
    TEST_ASSERT_EQUAL_INT(0, measure_check(&s));
    s.boot_mode = 1u; /* any change breaks the CRC */
    TEST_ASSERT_EQUAL_INT(-3, measure_check(&s));
    s.boot_mode = 2u;
    s.event[0].digest[0] ^= 1u; /* a forged event breaks the aggregate */
    TEST_ASSERT_EQUAL_INT(-2, measure_check(&s));
    TEST_ASSERT_TRUE(sizeof(bl_boot_share_t) <= 1024u);
    TEST_ASSERT_EQUAL_UINT32(0x34u, (uint32_t)offsetof(bl_boot_share_t, event));
}

static void test_ut43_reset_cause_decode(void)
{
    /* Values and priority of repo 1's bm_reset_resolve() (shared contract). */
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_UNKNOWN, bshr_reset_decode(0u, 0));
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_UNKNOWN, bshr_reset_decode(1u << 24, 0)); /* RMVF only */
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_PIN, bshr_reset_decode(BSHR_CSR_PINRSTF, 0));
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_SOFTWARE,
                            bshr_reset_decode(BSHR_CSR_SFTRSTF | BSHR_CSR_PINRSTF, 0));
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_IWDG,
                            bshr_reset_decode(BSHR_CSR_IWDGRSTF | BSHR_CSR_PINRSTF, 0));
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_WWDG, bshr_reset_decode(BSHR_CSR_WWDGRSTF, 0));
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_LOWPOWER, bshr_reset_decode(BSHR_CSR_LPWRRSTF, 0));
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_BOR,
                            bshr_reset_decode(BSHR_CSR_BORRSTF | BSHR_CSR_IWDGRSTF, 0));
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_STANDBY_WAKE, bshr_reset_decode(BSHR_CSR_BORRSTF, 1));
    /* A power-on reset sets POR, PIN and BOR together: it is power-on. */
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_POR, bshr_reset_decode(BSHR_CSR_PORRSTF | BSHR_CSR_PINRSTF |
                                                              BSHR_CSR_BORRSTF, 1));
    /* The raw byte an application saw before the fix: 0x1F was "unknown". */
    TEST_ASSERT_EQUAL_UINT8(BSHR_RESET_POR, bshr_reset_decode(0x1Fu << 24, 0));
    TEST_ASSERT_EQUAL_UINT32(0x31u, (uint32_t)offsetof(bl_boot_share_t, csr_flags));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ut43_aggregate_is_pcr_extend);
    RUN_TEST(test_ut43_seal_and_check);
    RUN_TEST(test_ut43_reset_cause_decode);
    return UNITY_END();
}
