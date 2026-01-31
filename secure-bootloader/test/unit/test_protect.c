/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UT-40: option-byte decoding from raw FLASH_OPTCR values (RDP levels, WRP
 * mask, BOR, WDG_SW), the profile check, the DID 0xFD00 flags, the
 * canonical encoding and the provisioning value (SB-PROT-01, -02, -03,
 * -05). RM0090 s3.9.9 gives the field layout and the reset value.
 * UT-41: the MPU region table (SB-MPU-01): regions, sizes, alignment and
 * attributes, and the RASR encodings (ARMv7-M ARM B3.5.9).
 */
#include <string.h>

#include "mpu_cfg.h"
#include "protect.h"
#include "tsn_layout.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

#define OPTCR_RESET 0x0FFFAAEDu /* RM0090 s3.9.9 */

static void test_ut40_reset_value_decodes_as_open_dev_part(void)
{
    optbytes_t o;
    optbytes_decode(OPTCR_RESET, &o);
    TEST_ASSERT_TRUE(o.optlock);
    TEST_ASSERT_EQUAL_UINT8(BOR_OFF, o.bor_lev);
    TEST_ASSERT_TRUE(o.wdg_sw);
    TEST_ASSERT_EQUAL_HEX8(0xAA, o.rdp_byte);
    TEST_ASSERT_EQUAL_UINT8(0u, o.rdp_level);
    TEST_ASSERT_EQUAL_HEX16(0x0FFF, o.nwrp);
    TEST_ASSERT_TRUE(optbytes_match(&o, false));
    TEST_ASSERT_FALSE(optbytes_match(&o, true));
    TEST_ASSERT_EQUAL_HEX8(0x00, optbytes_flags(&o, false));
    TEST_ASSERT_EQUAL_HEX8(0x12, optbytes_flags(&o, true)); /* production, mismatch */
}

static void test_ut40_every_rdp_byte(void)
{
    for (uint32_t b = 0u; b < 256u; b++) {
        optbytes_t o;
        optbytes_decode((OPTCR_RESET & ~0xFF00u) | (b << 8), &o);
        uint8_t want = (b == 0xAAu) ? 0u : ((b == 0xCCu) ? 2u : 1u);
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(want, o.rdp_level, "RDP byte");
        TEST_ASSERT_EQUAL_HEX8((uint8_t)b, o.rdp_byte);
        /* only level 0 is a development part */
        TEST_ASSERT_EQUAL(want == 0u, optbytes_match(&o, false));
    }
}

static void test_ut40_provision_value(void)
{
    uint32_t v = optbytes_provision_value(OPTCR_RESET);
    /* nWRP0, nWRP1, nWRP11 cleared, RDP 0x55, BOR level 3, WDG_SW 0,
     * OPTLOCK and OPTSTRT 0, nRST_STOP and nRST_STDBY kept */
    TEST_ASSERT_EQUAL_HEX32(0x07FC55C0u, v);
    optbytes_t o;
    optbytes_decode(v, &o);
    TEST_ASSERT_EQUAL_UINT8(1u, o.rdp_level);
    TEST_ASSERT_TRUE(optbytes_match(&o, true));
    TEST_ASSERT_EQUAL_HEX8(0x0E, optbytes_flags(&o, true));
    /* idempotent, and independent of the starting WRP and RDP */
    TEST_ASSERT_EQUAL_HEX32(v, optbytes_provision_value(v));
    TEST_ASSERT_EQUAL_HEX32(v, optbytes_provision_value((OPTCR_RESET & ~0x0FFFFF00u) | 0x0123CC00u));
}

static void test_ut40_each_production_condition_matters(void)
{
    const uint32_t good = optbytes_provision_value(OPTCR_RESET);
    optbytes_t o;
    optbytes_decode(good | (1u << (16 + 11)), &o); /* S11 not protected */
    TEST_ASSERT_FALSE(optbytes_match(&o, true));
    TEST_ASSERT_EQUAL_HEX8(0x16, optbytes_flags(&o, true));
    optbytes_decode(good | (1u << 16), &o);        /* S0 not protected */
    TEST_ASSERT_FALSE(optbytes_match(&o, true));
    optbytes_decode(good | (1u << 17), &o);        /* S1 not protected */
    TEST_ASSERT_FALSE(optbytes_match(&o, true));
    optbytes_decode(good & ~(1u << (16 + 5)), &o); /* extra WRP on S5 is fine */
    TEST_ASSERT_TRUE(optbytes_match(&o, true));
    optbytes_decode(good | (1u << 2), &o);         /* BOR level 2 */
    TEST_ASSERT_FALSE(optbytes_match(&o, true));
    optbytes_decode(good | (1u << 5), &o);         /* software watchdog */
    TEST_ASSERT_FALSE(optbytes_match(&o, true));
    optbytes_decode((good & ~0xFF00u) | 0xAA00u, &o); /* RDP 0 */
    TEST_ASSERT_FALSE(optbytes_match(&o, true));
    TEST_ASSERT_EQUAL_HEX8(0x1A, optbytes_flags(&o, true));
    optbytes_decode((good & ~0xFF00u) | 0xCC00u, &o); /* RDP 2 */
    TEST_ASSERT_TRUE(optbytes_match(&o, true));
    TEST_ASSERT_FALSE(optbytes_match(&o, false)); /* a dev build refuses a locked part */
}

static void test_ut40_canonical_encoding(void)
{
    optbytes_t o;
    uint8_t c[4];
    optbytes_decode(OPTCR_RESET, &o);
    optbytes_canonical(&o, c);
    const uint8_t want[4] = {0xAA, 0xFF, 0x0F, 0x07};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, c, 4);
    /* OPTLOCK and the reset-mode bits do not change the measurement */
    uint8_t c2[4];
    optbytes_decode(OPTCR_RESET & ~0xC1u, &o);
    optbytes_canonical(&o, c2);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(c, c2, 4);
}

static void test_ut41_region_table(void)
{
    mpu_region_t t[MPU_REGIONS];
    const uint32_t stack_bottom = 0x10000410u;
    TEST_ASSERT_EQUAL_UINT32(MPU_REGIONS, mpu_cfg_table(t, stack_bottom));
    for (uint32_t i = 0u; i < MPU_REGIONS; i++) {
        TEST_ASSERT_TRUE_MESSAGE(mpu_region_valid(&t[i]), "power-of-two size, aligned base");
    }
    /* exactly one executable region: the bootloader, privileged read-only */
    uint32_t exec = 0u;
    for (uint32_t i = 0u; i < MPU_REGIONS; i++) {
        if (!t[i].xn) {
            exec++;
            TEST_ASSERT_EQUAL_HEX32(TSN_BL_BASE, t[i].base);
            TEST_ASSERT_EQUAL_HEX32(TSN_BL_SIZE, t[i].size);
            TEST_ASSERT_EQUAL_UINT8(MPU_AP_PRO, t[i].ap);
        }
    }
    TEST_ASSERT_EQUAL_UINT32(1u, exec);
    /* flash data region below it, so the higher-numbered BL region wins */
    TEST_ASSERT_EQUAL_HEX32(TSN_FLASH_BASE, t[0].base);
    TEST_ASSERT_EQUAL_HEX32(TSN_FLASH_SIZE, t[0].size);
    TEST_ASSERT_EQUAL_UINT8(MPU_AP_RW, t[0].ap);
    /* peripherals are device memory */
    TEST_ASSERT_TRUE(t[4].device);
    TEST_ASSERT_EQUAL_HEX32(0x40000000u, t[4].base);
    /* SRAM and CCM read-write, execute-never */
    TEST_ASSERT_EQUAL_HEX32(0x10000000u, t[2].base);
    TEST_ASSERT_TRUE(t[2].xn);
    TEST_ASSERT_EQUAL_HEX32(0x20000000u, t[3].base);
    TEST_ASSERT_TRUE(t[3].xn);
    /* the stack guard: last (highest priority), 32 bytes, no access,
     * aligned down from the stack bottom */
    const mpu_region_t *g = &t[MPU_REGIONS - 1u];
    TEST_ASSERT_EQUAL_HEX32(0x10000400u, g->base);
    TEST_ASSERT_EQUAL_UINT32(32u, g->size);
    TEST_ASSERT_EQUAL_UINT8(MPU_AP_NONE, g->ap);
    TEST_ASSERT_TRUE(g->xn);
}

static void test_ut41_rasr_encodings(void)
{
    mpu_region_t t[MPU_REGIONS];
    (void)mpu_cfg_table(t, 0x10000400u);
    /* guard: XN, AP 000, normal WB (C, B), SIZE 4 (2^5 = 32), ENABLE */
    TEST_ASSERT_EQUAL_HEX32(0x10030009u, mpu_rasr(&t[MPU_REGIONS - 1u]));
    /* bootloader 32 KB: AP 101, SIZE 14, executable */
    TEST_ASSERT_EQUAL_HEX32(0x0503001Du, mpu_rasr(&t[1]));
    /* peripherals 512 MB: XN, AP 011, device (B only), SIZE 28 */
    TEST_ASSERT_EQUAL_HEX32(0x13010039u, mpu_rasr(&t[4]));
    /* flash 1 MB: XN, AP 011, normal, SIZE 19 */
    TEST_ASSERT_EQUAL_HEX32(0x13030027u, mpu_rasr(&t[0]));
}

static void test_ut41_region_validity(void)
{
    mpu_region_t r = {0x20000000u, 48u, MPU_AP_RW, true, false};
    TEST_ASSERT_FALSE(mpu_region_valid(&r)); /* not a power of two */
    r.size = 16u;
    TEST_ASSERT_FALSE(mpu_region_valid(&r)); /* below the 32-byte minimum */
    r.size = 0x1000u;
    r.base = 0x20000800u;
    TEST_ASSERT_FALSE(mpu_region_valid(&r)); /* base not aligned to size */
    r.base = 0x20001000u;
    TEST_ASSERT_TRUE(mpu_region_valid(&r));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ut40_reset_value_decodes_as_open_dev_part);
    RUN_TEST(test_ut40_every_rdp_byte);
    RUN_TEST(test_ut40_provision_value);
    RUN_TEST(test_ut40_each_production_condition_matters);
    RUN_TEST(test_ut40_canonical_encoding);
    RUN_TEST(test_ut41_region_table);
    RUN_TEST(test_ut41_rasr_encodings);
    RUN_TEST(test_ut41_region_validity);
    return UNITY_END();
}
