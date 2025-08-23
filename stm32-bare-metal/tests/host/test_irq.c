/* SPDX-License-Identifier: Apache-2.0 */
/* UT-IRQ-02, UT-IRQ-03: priority encoding, AIRCR, RTOS boundary, EXTI port
 * ownership, BASEPRI nesting. */
#include "unity.h"

#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_exti.h"
#include "bm_nvic.h"
#include "test_support.h"

void setUp(void)
{
    bm_test_reset();
}

void tearDown(void)
{
}

/* UT-IRQ-02: level n is written as n << 4; AIRCR carries VECTKEY. */
static void test_UT_IRQ_02_encoding(void)
{
    TEST_ASSERT_EQUAL_HEX8(0x50, bm_nvic_level_to_byte(5));
    TEST_ASSERT_EQUAL_HEX8(0xF0, bm_nvic_level_to_byte(15));
    TEST_ASSERT_EQUAL_HEX8(0x00, bm_nvic_level_to_byte(0));
    const uint32_t a = bm_nvic_aircr_value(0xFA050000UL);
    TEST_ASSERT_EQUAL_HEX32(0x05FA0000UL, a & 0xFFFF0000UL);
    TEST_ASSERT_EQUAL_HEX32(0x300UL, a & 0x700UL);
    TEST_ASSERT_EQUAL_HEX32(0, a & BM_SCB_AIRCR_SYSRESETREQ);
}

static void test_UT_IRQ_02_enable_writes_ipr(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_nvic_enable(BM_IRQ_USART2, 7));
    /* IRQ 38: IPR word 9, byte 2. */
    TEST_ASSERT_EQUAL_HEX32(0x00700000UL, bm_fake_get(0xE000E100UL + 0x300U + 36U));
    TEST_ASSERT_EQUAL_HEX32(1UL << 6, bm_fake_get(0xE000E104UL));
    TEST_ASSERT_EQUAL(7, bm_nvic_get_level(BM_IRQ_USART2));
    TEST_ASSERT_EQUAL(BM_OK, bm_nvic_enable(BM_IRQ_SYSTICK, 15));
    TEST_ASSERT_EQUAL_HEX32(0xF0000000UL, bm_fake_get(0xE000ED20UL) & 0xFF000000UL);
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_nvic_enable(BM_IRQ_USART2, 16));
}

/* UT-IRQ-03: RTOS-aware sources are refused at levels 0 to 4. */
static void test_UT_IRQ_03_rtos_boundary(void)
{
    for (uint8_t l = 0; l < 5; l++) {
        TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_nvic_enable_rtos(BM_IRQ_I2C1_EV, l));
    }
    TEST_ASSERT_EQUAL(BM_OK, bm_nvic_enable_rtos(BM_IRQ_I2C1_EV, 5));
}

/* UT-IRQ-03: EXTI line 0 mapped to PE refuses PA (the PA0/PE0 conflict). */
static void test_UT_IRQ_03_exti_busy(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(0, BM_PORT_E, BM_EXTI_RISING, NULL, NULL));
    TEST_ASSERT_EQUAL(BM_ERR_BUSY, bm_exti_config(0, BM_PORT_A, BM_EXTI_RISING, NULL, NULL));
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(0, BM_PORT_E, BM_EXTI_FALLING, NULL, NULL));
    /* PR cleared by writing 1 before IMR unmask. */
    const long pr = bm_fake_log_find(0, BM_EXTI_BASE + 0x14U, 1U, 1U);
    const long imr = bm_fake_log_find((size_t)(pr < 0 ? 0 : pr), BM_EXTI_BASE + 0x00U, 1U, 1U);
    TEST_ASSERT_TRUE(pr >= 0 && imr > pr);
    bm_exti_release(0);
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(0, BM_PORT_A, BM_EXTI_RISING, NULL, NULL));
    bm_exti_release(0);
}

/* UT-IRQ-03: BASEPRI nesting restores; an existing stricter mask is kept. */
static void test_UT_IRQ_03_basepri_nesting(void)
{
    const uint32_t a = bm_crit_enter();
    TEST_ASSERT_EQUAL_HEX32(0x50, g_fake_basepri);
    const uint32_t b = bm_crit_enter();
    TEST_ASSERT_EQUAL_HEX32(0x50, g_fake_basepri);
    bm_crit_exit(b);
    TEST_ASSERT_EQUAL_HEX32(0x50, g_fake_basepri);
    bm_crit_exit(a);
    TEST_ASSERT_EQUAL_HEX32(0, g_fake_basepri);
    g_fake_basepri = 0x20; /* stricter */
    const uint32_t c = bm_crit_enter();
    TEST_ASSERT_EQUAL_HEX32(0x20, g_fake_basepri);
    bm_crit_exit(c);
    TEST_ASSERT_EQUAL_HEX32(0x20, g_fake_basepri);
    const uint32_t d = bm_crit_enter_all();
    TEST_ASSERT_EQUAL(1, g_fake_primask);
    bm_crit_exit_all(d);
    TEST_ASSERT_EQUAL(0, g_fake_primask);
}

static uint32_t s_cb_count;
static void cb(uint8_t line, void *ctx)
{
    (void)ctx;
    (void)line;
    s_cb_count++;
}

/* BM-IRQ-06: dispatch clears only the pending bit, then calls back. */
static void test_UT_IRQ_03_dispatch_clears_bit(void)
{
    TEST_ASSERT_EQUAL(BM_OK, bm_exti_config(7, BM_PORT_E, BM_EXTI_RISING, cb, NULL));
    bm_fake_put(BM_EXTI_BASE + 0x14U, (1UL << 7) | (1UL << 9));
    bm_fake_log_clear();
    s_cb_count = 0;
    bm_exti_dispatch(0x03E0UL);
    TEST_ASSERT_EQUAL(1, s_cb_count);
    TEST_ASSERT_EQUAL(1, bm_fake_log_writes_to(BM_EXTI_BASE + 0x14U));
    TEST_ASSERT_EQUAL_HEX32(1UL << 7, bm_fake_log(0)->value);
    bm_exti_release(7);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_IRQ_02_encoding);
    RUN_TEST(test_UT_IRQ_02_enable_writes_ipr);
    RUN_TEST(test_UT_IRQ_03_rtos_boundary);
    RUN_TEST(test_UT_IRQ_03_exti_busy);
    RUN_TEST(test_UT_IRQ_03_basepri_nesting);
    RUN_TEST(test_UT_IRQ_03_dispatch_clears_bit);
    return UNITY_END();
}
