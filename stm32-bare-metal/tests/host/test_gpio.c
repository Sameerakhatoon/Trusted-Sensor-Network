/* SPDX-License-Identifier: Apache-2.0 */
/* UT-GPIO-01, UT-GPIO-02: glitch-free output configuration, BSRR writes,
 * board pin table checks. */
#include <string.h>

#include "unity.h"

#include "bm_gpio.h"
#include "mb997.h"
#include "test_support.h"

#define GPIOD (BM_GPIOA_BASE + 3U * BM_GPIO_STRIDE)

void setUp(void)
{
    bm_test_reset();
}

void tearDown(void)
{
}

/* UT-GPIO-01: the output level reaches BSRR before MODER selects output. */
static void test_UT_GPIO_01_level_before_mode(void)
{
    const bm_gpio_cfg_t c = {BM_PORT_D, 4U, BM_GPIO_MODE_OUT, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_LOW, BM_GPIO_PULL_NONE,
                             0U,        1U};
    TEST_ASSERT_EQUAL(BM_OK, bm_gpio_config(&c));
    const long bsrr = bm_fake_log_find(0, GPIOD + 0x18U, 0, 0);
    const long moder = bm_fake_log_find(0, GPIOD + 0x00U, 0, 0);
    TEST_ASSERT_TRUE(bsrr >= 0);
    TEST_ASSERT_TRUE(moder > bsrr);
    TEST_ASSERT_EQUAL_HEX32(1UL << 4, bm_fake_log((size_t)bsrr)->value);
    TEST_ASSERT_EQUAL_HEX32(1UL << 8, bm_fake_get(GPIOD) & (3UL << 8));
}

/* UT-GPIO-01: set and clear are single BSRR writes, no ODR read-modify-write. */
static void test_UT_GPIO_01_set_clear_single_write(void)
{
    bm_fake_log_clear();
    bm_gpio_set(BM_PORT_D, 12U);
    bm_gpio_clear(BM_PORT_D, 13U);
    TEST_ASSERT_EQUAL(2, bm_fake_log_count());
    TEST_ASSERT_EQUAL_HEX32(GPIOD + 0x18U, bm_fake_log(0)->addr);
    TEST_ASSERT_EQUAL_HEX32(1UL << 12, bm_fake_log(0)->value);
    TEST_ASSERT_EQUAL_HEX32(1UL << 29, bm_fake_log(1)->value);
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(GPIOD + 0x14U));
}

static void test_UT_GPIO_01_af_and_badarg(void)
{
    const bm_gpio_cfg_t c = {BM_PORT_D, 12U, BM_GPIO_MODE_AF, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_LOW, BM_GPIO_PULL_NONE,
                             2U,        0U};
    TEST_ASSERT_EQUAL(BM_OK, bm_gpio_config(&c));
    TEST_ASSERT_EQUAL_HEX32(2UL << 16, bm_fake_get(GPIOD + 0x24U) & (0xFUL << 16));
    bm_gpio_cfg_t bad = c;
    bad.pin = 16U;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_gpio_config(&bad));
}

static void test_UT_GPIO_01_lock_sequence(void)
{
    /* The fake keeps LCKK as written last (1), as the part does after the
     * key sequence. */
    TEST_ASSERT_EQUAL(BM_OK, bm_gpio_lock(BM_PORT_D, 0x1000U));
    TEST_ASSERT_EQUAL(3, bm_fake_log_writes_to(GPIOD + 0x1CU));
    TEST_ASSERT_EQUAL_HEX32(0x11000UL, bm_fake_log(0)->value);
    TEST_ASSERT_EQUAL_HEX32(0x01000UL, bm_fake_log(1)->value);
    TEST_ASSERT_EQUAL_HEX32(0x11000UL, bm_fake_log(2)->value);
}

/* UT-GPIO-02: the board table has no duplicate pin; a planted one is found. */
static void test_UT_GPIO_02_board_table(void)
{
    TEST_ASSERT_EQUAL(-1, bm_board_check_pins(g_bm_board_pins, BM_PIN_COUNT));
    bm_board_pin_t copy[BM_PIN_COUNT];
    memcpy(copy, g_bm_board_pins, sizeof copy);
    copy[BM_PIN_TP3].cfg = copy[BM_PIN_LED_GREEN].cfg; /* PD12 twice */
    TEST_ASSERT_TRUE(bm_board_check_pins(copy, BM_PIN_COUNT) >= 0);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_UT_GPIO_01_level_before_mode);
    RUN_TEST(test_UT_GPIO_01_set_clear_single_write);
    RUN_TEST(test_UT_GPIO_01_af_and_badarg);
    RUN_TEST(test_UT_GPIO_01_lock_sequence);
    RUN_TEST(test_UT_GPIO_02_board_table);
    return UNITY_END();
}
