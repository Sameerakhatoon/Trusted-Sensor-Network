/* SPDX-License-Identifier: Apache-2.0 */
#include "mb997.h"

#define PIN(port_, pin_, mode_, otype_, speed_, pull_, af_, init_)                                                     \
    {                                                                                                                  \
        .port = (port_), .pin = (pin_), .mode = (mode_), .otype = (otype_), .speed = (speed_), .pull = (pull_),        \
        .af = (af_), .initial = (init_)                                                                                \
    }

#define AF_PP(port_, pin_, speed_, af_)                                                                                \
    PIN(port_, pin_, BM_GPIO_MODE_AF, BM_GPIO_PUSHPULL, speed_, BM_GPIO_PULL_NONE, af_, 0U)
#define OUT_PP(port_, pin_, speed_, init_)                                                                             \
    PIN(port_, pin_, BM_GPIO_MODE_OUT, BM_GPIO_PUSHPULL, speed_, BM_GPIO_PULL_NONE, 0U, init_)
#define IN(port_, pin_, pull_) PIN(port_, pin_, BM_GPIO_MODE_IN, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_LOW, pull_, 0U, 0U)

/* Speed choice (A3): console and I2C slow edges, SPI high, trace pins very
 * high. Rationale and DS8626 I/O AC characteristics reference in
 * docs/hw/pinmap.md. */
const bm_board_pin_t g_bm_board_pins[BM_PIN_COUNT] = {
    [BM_PIN_USART2_TX] = {"PA2 USART2_TX", "USART2", AF_PP(BM_PORT_A, 2U, BM_GPIO_SPEED_MEDIUM, 7U)},
    [BM_PIN_USART2_RX] = {"PA3 USART2_RX", "USART2",
                          PIN(BM_PORT_A, 3U, BM_GPIO_MODE_AF, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_MEDIUM, BM_GPIO_PULL_UP,
                              7U, 0U)},
    [BM_PIN_SPI1_SCK] = {"PA5 SPI1_SCK", "SPI1", AF_PP(BM_PORT_A, 5U, BM_GPIO_SPEED_HIGH, 5U)},
    [BM_PIN_SPI1_MISO] = {"PA6 SPI1_MISO", "SPI1", AF_PP(BM_PORT_A, 6U, BM_GPIO_SPEED_HIGH, 5U)},
    [BM_PIN_SPI1_MOSI] = {"PA7 SPI1_MOSI", "SPI1", AF_PP(BM_PORT_A, 7U, BM_GPIO_SPEED_HIGH, 5U)},
    [BM_PIN_ACC_CS] = {"PE3 ACC_CS", "SPI1", OUT_PP(BM_PORT_E, 3U, BM_GPIO_SPEED_HIGH, 1U)},
    [BM_PIN_ACC_INT1] = {"PE0 ACC_INT1", "EXTI0", IN(BM_PORT_E, 0U, BM_GPIO_PULL_NONE)},
    [BM_PIN_ACC_INT2] = {"PE1 ACC_INT2", "EXTI1", IN(BM_PORT_E, 1U, BM_GPIO_PULL_NONE)},
    /* I2C: open drain, no internal pull-up (about 40 kohm, too weak for
     * 400 kHz; DS8626 I/O static characteristics). */
    [BM_PIN_I2C1_SCL] = {"PB6 I2C1_SCL", "I2C1",
                         PIN(BM_PORT_B, 6U, BM_GPIO_MODE_AF, BM_GPIO_OPENDRAIN, BM_GPIO_SPEED_MEDIUM, BM_GPIO_PULL_NONE,
                             4U, 1U)},
    [BM_PIN_I2C1_SDA] = {"PB9 I2C1_SDA", "I2C1",
                         PIN(BM_PORT_B, 9U, BM_GPIO_MODE_AF, BM_GPIO_OPENDRAIN, BM_GPIO_SPEED_MEDIUM, BM_GPIO_PULL_NONE,
                             4U, 1U)},
    [BM_PIN_CS43L22_RESET] = {"PD4 CS43L22_RESET", "GPIO", OUT_PP(BM_PORT_D, 4U, BM_GPIO_SPEED_LOW, 0U)},
    /* CAN RX pull-up: leaving init needs 11 recessive bits (section 6.15). */
    [BM_PIN_CAN1_RX] = {"PD0 CAN1_RX", "CAN1",
                        PIN(BM_PORT_D, 0U, BM_GPIO_MODE_AF, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_HIGH, BM_GPIO_PULL_UP, 9U,
                            0U)},
    [BM_PIN_CAN1_TX] = {"PD1 CAN1_TX", "CAN1", AF_PP(BM_PORT_D, 1U, BM_GPIO_SPEED_HIGH, 9U)},
    [BM_PIN_LED_GREEN] = {"PD12 LD4 TIM4_CH1", "TIM4", AF_PP(BM_PORT_D, 12U, BM_GPIO_SPEED_LOW, 2U)},
    [BM_PIN_LED_ORANGE] = {"PD13 LD3 TIM4_CH2", "TIM4", AF_PP(BM_PORT_D, 13U, BM_GPIO_SPEED_LOW, 2U)},
    [BM_PIN_LED_RED] = {"PD14 LD5 TIM4_CH3", "TIM4", AF_PP(BM_PORT_D, 14U, BM_GPIO_SPEED_LOW, 2U)},
    [BM_PIN_LED_BLUE] = {"PD15 LD6 TIM4_CH4", "TIM4", AF_PP(BM_PORT_D, 15U, BM_GPIO_SPEED_LOW, 2U)},
    [BM_PIN_TIM3_IC] = {"PB4 TIM3_CH1", "TIM3", AF_PP(BM_PORT_B, 4U, BM_GPIO_SPEED_LOW, 2U)},
    [BM_PIN_POT_ADC] = {"PA1 ADC123_IN1", "ADC1",
                        PIN(BM_PORT_A, 1U, BM_GPIO_MODE_ANALOG, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_LOW, BM_GPIO_PULL_NONE,
                            0U, 0U)},
    [BM_PIN_BUTTON] = {"PA0 B1 WKUP", "GPIO", IN(BM_PORT_A, 0U, BM_GPIO_PULL_NONE)},
    [BM_PIN_MCO1] = {"PA8 MCO1", "RCC", AF_PP(BM_PORT_A, 8U, BM_GPIO_SPEED_VERYHIGH, 0U)},
    [BM_PIN_SWO] = {"PB3 SWO", "DBG", AF_PP(BM_PORT_B, 3U, BM_GPIO_SPEED_VERYHIGH, 0U)},
    [BM_PIN_SWDIO] = {"PA13 SWDIO", "DBG", AF_PP(BM_PORT_A, 13U, BM_GPIO_SPEED_VERYHIGH, 0U)},
    [BM_PIN_SWCLK] = {"PA14 SWCLK", "DBG", AF_PP(BM_PORT_A, 14U, BM_GPIO_SPEED_VERYHIGH, 0U)},
    [BM_PIN_TP0] = {"PE7 TP0", "TRACE", OUT_PP(BM_PORT_E, 7U, BM_GPIO_SPEED_VERYHIGH, 0U)},
    [BM_PIN_TP1] = {"PE8 TP1", "TRACE", OUT_PP(BM_PORT_E, 8U, BM_GPIO_SPEED_VERYHIGH, 0U)},
    [BM_PIN_TP2] = {"PE9 TP2", "TRACE", OUT_PP(BM_PORT_E, 9U, BM_GPIO_SPEED_VERYHIGH, 0U)},
    [BM_PIN_TP3] = {"PE10 TP3", "TRACE", OUT_PP(BM_PORT_E, 10U, BM_GPIO_SPEED_VERYHIGH, 0U)},
    /* Stuck-bus fixture: open drain through 330 ohm to SDA, released (high). */
    [BM_PIN_STUCK_SDA] = {"PE11 STUCK_SDA", "TEST",
                          PIN(BM_PORT_E, 11U, BM_GPIO_MODE_OUT, BM_GPIO_OPENDRAIN, BM_GPIO_SPEED_LOW, BM_GPIO_PULL_NONE,
                              0U, 1U)},
};

const bm_gpio_cfg_t *bm_board_pin(bm_pin_id_t id)
{
    return ((uint32_t)id < (uint32_t)BM_PIN_COUNT) ? &g_bm_board_pins[id].cfg : (const bm_gpio_cfg_t *)0;
}

int bm_board_check_pins(const bm_board_pin_t *pins, size_t n)
{
    for (size_t i = 0U; i < n; i++) {
        for (size_t j = i + 1U; j < n; j++) {
            if ((pins[i].cfg.port == pins[j].cfg.port) && (pins[i].cfg.pin == pins[j].cfg.pin)) {
                return (int)j;
            }
        }
        if (pins[i].cfg.pin > 15U) {
            return (int)i;
        }
    }
    return -1;
}
