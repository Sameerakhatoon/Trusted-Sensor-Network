/* SPDX-License-Identifier: Apache-2.0 */
/* UT-GPIO-01, UT-GPIO-02, UT-GPIO-03: glitch-free output configuration,
 * BSRR writes, board pin table checks, configuration fields, reads, the
 * lock failure path and parking of unused pins. */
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

#define GPIOA       (BM_GPIOA_BASE + 0U * BM_GPIO_STRIDE)
#define GPIOB       (BM_GPIOA_BASE + 1U * BM_GPIO_STRIDE)
#define GPIOC       (BM_GPIOA_BASE + 2U * BM_GPIO_STRIDE)
#define RCC_AHB1ENR (BM_RCC_BASE + 0x30U)
#define MODER(p)    ((p) + 0x00U)
#define OTYPER(p)   ((p) + 0x04U)
#define OSPEEDR(p)  ((p) + 0x08U)
#define PUPDR(p)    ((p) + 0x0CU)
#define IDR(p)      ((p) + 0x10U)
#define ODR(p)      ((p) + 0x14U)
#define BSRR(p)     ((p) + 0x18U)
#define LCKR(p)     ((p) + 0x1CU)
#define AFRH(p)     ((p) + 0x24U)

static void lckk_stuck_low(uint32_t addr, uint32_t *value)
{
    if (addr == LCKR(GPIOD)) {
        *value &= ~BM_GPIO_LCKR_LCKK; /* the key sequence was not accepted */
    }
}

/* UT-GPIO-03 (BM-GPIO-01): every field of a configuration is range checked
 * before any register is touched; an input gets no BSRR write; an
 * open-drain output starting low gets the BSRR reset bit before MODER; a
 * pin above 7 takes its alternate function from AFRH; each field lands in
 * its own register (RM0090 GPIO registers) without disturbing the
 * neighbouring pins; the port clock is enabled in RCC_AHB1ENR. */
static void test_UT_GPIO_03_config_fields(void)
{
    const bm_gpio_cfg_t ok = {BM_PORT_D, 5U, BM_GPIO_MODE_OUT, BM_GPIO_OPENDRAIN, BM_GPIO_SPEED_HIGH, BM_GPIO_PULL_DOWN,
                              0U,        0U};
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_gpio_config(NULL));
    bm_gpio_cfg_t bad = ok;
    bad.port = BM_PORT_COUNT;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_gpio_config(&bad));
    bad = ok;
    bad.af = 16U;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_gpio_config(&bad));
    bad = ok;
    bad.mode = (bm_gpio_mode_t)4;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_gpio_config(&bad));
    bad = ok;
    bad.speed = (bm_gpio_speed_t)4;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_gpio_config(&bad));
    bad = ok;
    bad.pull = (bm_gpio_pull_t)3;
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_gpio_config(&bad));
    TEST_ASSERT_EQUAL(0, bm_fake_log_count()); /* refused before any write */

    /* Open-drain output starting low, with the neighbours preset. */
    bm_fake_put(MODER(GPIOD), 0xFFFFFFFFUL & ~(3UL << 10));
    bm_fake_put(PUPDR(GPIOD), 0x55555555UL);
    TEST_ASSERT_EQUAL(BM_OK, bm_gpio_config(&ok));
    TEST_ASSERT_TRUE(bm_fake_get(RCC_AHB1ENR) & BM_BIT(3)); /* GPIODEN */
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(5), bm_fake_get(OTYPER(GPIOD)));
    TEST_ASSERT_EQUAL_HEX32(2UL << 10, bm_fake_get(OSPEEDR(GPIOD)));
    TEST_ASSERT_EQUAL_HEX32((0x55555555UL & ~(3UL << 10)) | (2UL << 10), bm_fake_get(PUPDR(GPIOD)));
    TEST_ASSERT_EQUAL_HEX32((0xFFFFFFFFUL & ~(3UL << 10)) | (1UL << 10), bm_fake_get(MODER(GPIOD)));
    const long bsrr = bm_fake_log_find(0, BSRR(GPIOD), 0, 0);
    const long moder = bm_fake_log_find(0, MODER(GPIOD), 0, 0);
    TEST_ASSERT_TRUE((bsrr >= 0) && (moder > bsrr));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(5 + 16), bm_fake_log((size_t)bsrr)->value); /* BR5: low */
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(AFRH(GPIOD)));

    /* Input with pull-up: no output level is written. */
    bm_fake_log_clear();
    const bm_gpio_cfg_t in = {BM_PORT_D, 6U, BM_GPIO_MODE_IN, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_LOW, BM_GPIO_PULL_UP,
                              0U,        1U};
    TEST_ASSERT_EQUAL(BM_OK, bm_gpio_config(&in));
    TEST_ASSERT_EQUAL(0, bm_fake_log_writes_to(BSRR(GPIOD)));
    TEST_ASSERT_EQUAL_HEX32(0U, bm_fake_get(MODER(GPIOD)) & (3UL << 12));
    TEST_ASSERT_EQUAL_HEX32(1UL << 12, bm_fake_get(PUPDR(GPIOD)) & (3UL << 12));

    /* AF 7 on pin 9 goes to AFRH bits 7:4; the level is driven high. */
    bm_fake_log_clear();
    const bm_gpio_cfg_t af = {
        BM_PORT_D, 9U, BM_GPIO_MODE_AF, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_VERYHIGH, BM_GPIO_PULL_NONE, 7U, 1U};
    TEST_ASSERT_EQUAL(BM_OK, bm_gpio_config(&af));
    TEST_ASSERT_EQUAL_HEX32(7UL << 4, bm_fake_get(AFRH(GPIOD)));
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(9), bm_fake_log((size_t)bm_fake_log_find(0, BSRR(GPIOD), 0, 0))->value);
    TEST_ASSERT_EQUAL_HEX32(2UL << 18, bm_fake_get(MODER(GPIOD)) & (3UL << 18));
    TEST_ASSERT_EQUAL_HEX32(3UL << 18, bm_fake_get(OSPEEDR(GPIOD)) & (3UL << 18));
}

/* UT-GPIO-03 (BM-GPIO-02): toggle is one BSRR write chosen from ODR (reset
 * when high, set when low); reads come from IDR and ODR. */
static void test_UT_GPIO_03_toggle_and_read(void)
{
    bm_fake_put(ODR(GPIOD), BM_BIT(12));
    bm_fake_put(IDR(GPIOD), BM_BIT(0));
    bm_fake_log_clear();
    bm_gpio_toggle(BM_PORT_D, 12U);
    bm_gpio_toggle(BM_PORT_D, 13U);
    TEST_ASSERT_EQUAL(2, bm_fake_log_count());
    TEST_ASSERT_EQUAL_HEX32(BSRR(GPIOD), bm_fake_log(0)->addr);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(12 + 16), bm_fake_log(0)->value);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(13), bm_fake_log(1)->value);
    TEST_ASSERT_TRUE(bm_gpio_read(BM_PORT_D, 0U));
    TEST_ASSERT_FALSE(bm_gpio_read(BM_PORT_D, 12U));
    TEST_ASSERT_TRUE(bm_gpio_read_output(BM_PORT_D, 12U));
    TEST_ASSERT_FALSE(bm_gpio_read_output(BM_PORT_D, 0U));
    bm_gpio_write(BM_PORT_D, 3U, true);
    bm_gpio_write(BM_PORT_D, 3U, false);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(3), bm_fake_log(2)->value);
    TEST_ASSERT_EQUAL_HEX32(BM_BIT(3 + 16), bm_fake_log(3)->value);
}

/* UT-GPIO-03 (BM-GPIO-04): a lock whose LCKK does not read back set is a
 * hardware error; a port outside A to I is refused without a write. */
static void test_UT_GPIO_03_lock_failure(void)
{
    TEST_ASSERT_EQUAL(BM_ERR_BADARG, bm_gpio_lock(BM_PORT_COUNT, 0x1U));
    TEST_ASSERT_EQUAL(0, bm_fake_log_count());
    bm_fake_set_read_hook(lckk_stuck_low);
    TEST_ASSERT_EQUAL(BM_ERR_HW, bm_gpio_lock(BM_PORT_D, 0x0003U));
    TEST_ASSERT_EQUAL(3, bm_fake_log_writes_to(LCKR(GPIOD)));
    TEST_ASSERT_EQUAL(2, bm_fake_reads_of(LCKR(GPIOD))); /* the two reads of the sequence */
}

/* UT-GPIO-03 (BM-GPIO-03): parking puts every unused pin in analog mode
 * with no pull, PUPDR before MODER, and keeps the SWD pins (PA13, PA14),
 * SWO (PB3) and the pins in use. */
static void test_UT_GPIO_03_park_unused(void)
{
    bm_fake_put(MODER(GPIOA), 0x28000000UL); /* PA13, PA14 alternate function after reset */
    bm_fake_put(PUPDR(GPIOA), 0x24000000UL); /* PA13 pull-up, PA14 pull-down */
    bm_gpio_park_unused(BM_PORT_A, BM_BIT(2) | BM_BIT(3));
    TEST_ASSERT_EQUAL_HEX32(0x28000000UL | (0xFFFFFFFFUL & ~(0x3CUL << 24) & ~0xF0UL), bm_fake_get(MODER(GPIOA)));
    TEST_ASSERT_EQUAL_HEX32(0x24000000UL, bm_fake_get(PUPDR(GPIOA)));
    TEST_ASSERT_TRUE(bm_fake_log_find(0, PUPDR(GPIOA), 0, 0) < bm_fake_log_find(0, MODER(GPIOA), 0, 0));
    TEST_ASSERT_TRUE(bm_fake_get(RCC_AHB1ENR) & BM_BIT(0)); /* GPIOAEN */

    bm_fake_put(PUPDR(GPIOB), 0xFFFFFFFFUL);
    bm_gpio_park_unused(BM_PORT_B, 0U);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFUL & ~(3UL << 6), bm_fake_get(MODER(GPIOB)));
    TEST_ASSERT_EQUAL_HEX32(3UL << 6, bm_fake_get(PUPDR(GPIOB))); /* SWO keeps its pull */

    bm_gpio_park_unused(BM_PORT_C, 0xFFFEU);
    TEST_ASSERT_EQUAL_HEX32(3UL, bm_fake_get(MODER(GPIOC))); /* only PC0 parked */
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
    RUN_TEST(test_UT_GPIO_03_config_fields);
    RUN_TEST(test_UT_GPIO_03_toggle_and_read);
    RUN_TEST(test_UT_GPIO_03_lock_failure);
    RUN_TEST(test_UT_GPIO_03_park_unused);
    return UNITY_END();
}
