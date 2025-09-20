/* SPDX-License-Identifier: Apache-2.0 */
/* UT-PWR-03 (BM-RST-03): the PVD is enabled at PLS = 101 on the rising
 * EXTI 16 edge (falling supply); when it fires the handler sets the flag
 * and new flash operations are refused, and a PVD event with PVDO clear
 * (supply back above the threshold) changes nothing. */
#include "unity.h"

#include "bm_flash.h"
#include "bm_pwr.h"
#include "bm_regs.h"
#include "bm_sup.h"
#include "regs_fake.h"
#include "test_support.h"

#define PWR_CR    (BM_PWR_BASE + 0x00U)
#define PWR_CSR   (BM_PWR_BASE + 0x04U)
#define EXTI_IMR  (BM_EXTI_BASE + 0x00U)
#define EXTI_RTSR (BM_EXTI_BASE + 0x08U)
#define EXTI_FTSR (BM_EXTI_BASE + 0x0CU)
#define LINE_PVD  BM_BIT(16)

void PVD_IRQHandler(void);

void setUp(void)
{
    bm_test_reset();
    bm_flash_set_inhibit(false);
}

void tearDown(void)
{
    bm_flash_set_inhibit(false);
}

static void test_UT_PWR_03_pvd_level_and_edge(void)
{
    TEST_ASSERT_EQUAL_UINT32(5U, BM_PWR_PLS_FW);  /* RM0090 PLS = 101 */
    TEST_ASSERT_EQUAL_UINT32(7U, BM_PWR_PLS_2V9); /* RM0090 PLS = 111 */
    TEST_ASSERT_EQUAL(BM_OK, bm_sup_pvd_enable());
    const uint32_t cr = bm_fake_get(PWR_CR);
    TEST_ASSERT_EQUAL_UINT32(5U, (cr & BM_PWR_CR_PLS_Msk) >> BM_PWR_CR_PLS_Pos);
    TEST_ASSERT_TRUE(cr & BM_PWR_CR_PVDE);
    TEST_ASSERT_TRUE(bm_fake_get(EXTI_IMR) & LINE_PVD);
    TEST_ASSERT_TRUE(bm_fake_get(EXTI_RTSR) & LINE_PVD);
    TEST_ASSERT_FALSE(bm_fake_get(EXTI_FTSR) & LINE_PVD);
}

static void test_UT_PWR_03_pvd_event_inhibits_flash(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_sup_pvd_enable());
    TEST_ASSERT_FALSE(bm_sup_pvd_seen());
    bm_fake_put(PWR_CSR, 0U); /* supply above the threshold: a stray event */
    PVD_IRQHandler();
    TEST_ASSERT_FALSE(bm_sup_pvd_seen());
    TEST_ASSERT_FALSE(bm_flash_inhibited());
    bm_fake_put(PWR_CSR, BM_PWR_CSR_PVDO); /* VDD below the PVD level */
    PVD_IRQHandler();
    TEST_ASSERT_TRUE(bm_sup_pvd_seen());
    TEST_ASSERT_TRUE(bm_flash_inhibited());
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bm_flash_erase_sector(11));
    const uint32_t w = 0x12345678UL;
    TEST_ASSERT_EQUAL(BM_ERR_STATE, bm_flash_program(0x080E0000UL, &w, 4U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_PWR_03_pvd_level_and_edge);
    RUN_TEST(test_UT_PWR_03_pvd_event_inhibits_flash);
    return UNITY_END();
}
