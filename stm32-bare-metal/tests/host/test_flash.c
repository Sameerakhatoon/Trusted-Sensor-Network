/* SPDX-License-Identifier: Apache-2.0 */
/* UT-FLASH-01 to UT-FLASH-04 against the flash interface fake. */
#include <string.h>

#include "unity.h"

#include "bm_flash.h"
#include "bm_regs.h"
#include "test_support.h"

#define KEYR (BM_FLASHIF_BASE + 0x04U)
#define SR   (BM_FLASHIF_BASE + 0x0CU)
#define CR   (BM_FLASHIF_BASE + 0x10U)
#define ACR  (BM_FLASHIF_BASE + 0x00U)

extern uint8_t g_bm_fake_flash[];

void setUp(void)
{
    bm_test_reset();
    memset(g_bm_fake_flash, 0xFF, 0x100000);
    bm_fake_put(CR, BM_FLASH_CR_LOCK);
    bm_flash_set_image_range(0x08000000UL, 0x08008000UL);
    TEST_ASSERT_EQUAL(BM_OK, bm_flash_init(NULL, 0));
}

void tearDown(void)
{
}

/* UT-FLASH-01: key order, LOCK verified, PSIZE x32 only. */
static void test_UT_FLASH_01_unlock_psize(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_flash_unlock());
    TEST_ASSERT_EQUAL(2, bm_fake_log_writes_to(KEYR));
    const long k1 = bm_fake_log_find(0, KEYR, 0, 0);
    TEST_ASSERT_EQUAL_HEX32(0x45670123UL, bm_fake_log((size_t)k1)->value);
    TEST_ASSERT_EQUAL_HEX32(0xCDEF89ABUL, bm_fake_log((size_t)k1 + 1U)->value);
    bm_flash_lock();
    TEST_ASSERT_TRUE(bm_fake_get(CR) & BM_FLASH_CR_LOCK);
    /* A part that stays locked is reported. */
    bm_fake_set_write_hook(NULL);
    TEST_ASSERT_EQUAL(BM_ERR_HW, bm_flash_unlock());
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_flash_set_psize(BM_FLASH_PSIZE_X64));
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_flash_set_psize(BM_FLASH_PSIZE_X8));
    TEST_ASSERT_EQUAL(BM_OK, bm_flash_set_psize(BM_FLASH_PSIZE_X32));
}

/* UT-FLASH-02: erase sequence SER, SNB, PSIZE then STRT; lock and cache
 * reset afterwards; program sequence PG per word with read-back. */
static void test_UT_FLASH_02_sequences(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_flash_erase_sector(11));
    const uint32_t want = BM_FLASH_CR_SER | (11UL << BM_FLASH_CR_SNB_Pos) | (2UL << BM_FLASH_CR_PSIZE_Pos);
    const long setup = bm_fake_log_find(0, CR, want | BM_FLASH_CR_STRT, want);
    const long strt = bm_fake_log_find(0, CR, BM_FLASH_CR_STRT, BM_FLASH_CR_STRT);
    TEST_ASSERT_TRUE(setup >= 0);
    TEST_ASSERT_TRUE(strt > setup);
    TEST_ASSERT_TRUE(bm_fake_get(CR) & BM_FLASH_CR_LOCK);
    TEST_ASSERT_EQUAL(0, bm_fake_get(CR) & BM_FLASH_CR_SER);
    TEST_ASSERT_TRUE(bm_fake_log_find((size_t)strt, ACR, BM_FLASH_ACR_DCRST, BM_FLASH_ACR_DCRST) > strt);
    TEST_ASSERT_TRUE(bm_flash_is_erased(0x080E0000UL, 0x20000));

    const uint32_t words[3] = {0x11111111UL, 0x22222222UL, 0x33333333UL};
    bm_fake_log_clear();
    TEST_ASSERT_EQUAL(BM_OK, bm_flash_program(0x080E0010UL, words, sizeof words));
    TEST_ASSERT_TRUE(bm_fake_log_find(0, CR, BM_FLASH_CR_PG | BM_FLASH_CR_PSIZE_Msk,
                                      BM_FLASH_CR_PG | (2UL << BM_FLASH_CR_PSIZE_Pos)) >= 0);
    TEST_ASSERT_EQUAL_MEMORY(words, &g_bm_fake_flash[0xE0010], sizeof words);
    TEST_ASSERT_EQUAL(0, bm_fake_get(CR) & BM_FLASH_CR_PG);
    TEST_ASSERT_FALSE(bm_flash_is_erased(0x080E0000UL, 0x20));
    bm_flash_stats_t st;
    bm_flash_get_stats(&st);
    TEST_ASSERT_EQUAL_UINT32(3, st.words_programmed);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_flash_program(0x080E0002UL, words, 4)); /* misaligned */
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_flash_program(0x080E0100UL, words, 3)); /* odd length */
    TEST_ASSERT_EQUAL_UINT32(4000000UL, bm_flash_erase_timeout_us(11));
    TEST_ASSERT_EQUAL_UINT32(2200000UL, bm_flash_erase_timeout_us(4));
    TEST_ASSERT_EQUAL_UINT32(1000000UL, bm_flash_erase_timeout_us(0));
}

/* UT-FLASH-03: each SR error flag has its own code and is cleared by
 * writing 1 to it. */
static void test_UT_FLASH_03_errors(void)
{
    TEST_ASSERT_EQUAL(BM_FLASH_ERR_PGS, bm_flash_sr_to_err(BM_FLASH_SR_PGSERR));
    TEST_ASSERT_EQUAL(BM_FLASH_ERR_PGP, bm_flash_sr_to_err(BM_FLASH_SR_PGPERR));
    TEST_ASSERT_EQUAL(BM_FLASH_ERR_PGA, bm_flash_sr_to_err(BM_FLASH_SR_PGAERR));
    TEST_ASSERT_EQUAL(BM_FLASH_ERR_WRP, bm_flash_sr_to_err(BM_FLASH_SR_WRPERR));
    TEST_ASSERT_EQUAL(BM_FLASH_ERR_OP, bm_flash_sr_to_err(BM_FLASH_SR_OPERR));
    TEST_ASSERT_EQUAL(BM_OK, bm_flash_sr_to_err(BM_FLASH_SR_EOP));
    const uint32_t flags[] = {BM_FLASH_SR_PGSERR, BM_FLASH_SR_PGPERR, BM_FLASH_SR_PGAERR, BM_FLASH_SR_WRPERR,
                              BM_FLASH_SR_OPERR};
    for (size_t i = 0; i < 5; i++) {
        bm_test_reset();
        bm_fake_put(CR, BM_FLASH_CR_LOCK);
        g_test_hw.flash_sr_on_op = flags[i];
        const bm_err_t err = bm_flash_erase_sector(11);
        TEST_ASSERT_EQUAL(bm_flash_sr_to_err(flags[i]), err);
        const long strt = bm_fake_log_find(0, CR, BM_FLASH_CR_STRT, BM_FLASH_CR_STRT);
        TEST_ASSERT_TRUE(bm_fake_log_find((size_t)strt, SR, flags[i], flags[i]) > strt);
    }
    bm_flash_stats_t st;
    bm_flash_get_stats(&st);
    TEST_ASSERT_TRUE(st.errors >= 5);
}

/* UT-FLASH-04: running image and protected ranges refused, non-erased
 * target word refused, erased check. */
static void test_UT_FLASH_04_ranges(void)
{
    const uint32_t w = 0xAAAAAAAAUL;
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_flash_program(0x08004000UL, &w, 4)); /* inside the image */
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_flash_erase_sector(0));
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_flash_program(0x07FFFFFCUL, &w, 4));
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_flash_program(0x080FFFFCUL, &w, 8)); /* past the end */
    const bm_flash_range_t prot[1] = {{0x080E0000UL, 0x08100000UL}};
    TEST_ASSERT_EQUAL(BM_OK, bm_flash_init(prot, 1));
    TEST_ASSERT_EQUAL(BM_ERR_BADADDR, bm_flash_erase_sector(11));
    TEST_ASSERT_EQUAL(BM_OK, bm_flash_init(NULL, 0));
    g_bm_fake_flash[0xE0040] = 0x00; /* not erased */
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bm_flash_program(0x080E0040UL, &w, 4));
    TEST_ASSERT_FALSE(bm_flash_is_erased(0x080E0000UL, 0x100));
    TEST_ASSERT_TRUE(bm_flash_is_erased(0x080E0100UL, 0x100));
    TEST_ASSERT_EQUAL(4, bm_flash_sector_of(0x08010000UL));
    TEST_ASSERT_EQUAL(11, bm_flash_sector_of(0x080FFFFFUL));
    TEST_ASSERT_EQUAL(3, bm_flash_sector_of(0x0800FFFFUL));
    TEST_ASSERT_EQUAL(-1, bm_flash_sector_of(0x08100000UL));
    TEST_ASSERT_EQUAL_HEX32(0x080A0000UL, bm_flash_sector_addr(9));
    TEST_ASSERT_EQUAL_UINT32(0x10000UL, bm_flash_sector_size(4));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_FLASH_01_unlock_psize);
    RUN_TEST(test_UT_FLASH_02_sequences);
    RUN_TEST(test_UT_FLASH_03_errors);
    RUN_TEST(test_UT_FLASH_04_ranges);
    return UNITY_END();
}
