/* SPDX-License-Identifier: Apache-2.0 */
/*
 * STM32F407G-DISC1 (MB997) board description: the single pin table
 * (section 4.3, BM-GPIO-05), LEDs, trace pins and the accelerometer wiring.
 * Pins and alternate functions: DS8626 alternate function table; on-board
 * connections: UM1472 Table 5 and the schematic. docs/hw/pinmap.md records
 * the reference for every row.
 */
#ifndef BM_MB997_H
#define BM_MB997_H

#include <stddef.h>
#include <stdint.h>

#include "bm_pins.h"

typedef enum {
    BM_PIN_USART2_TX = 0,
    BM_PIN_USART2_RX,
    BM_PIN_SPI1_SCK,
    BM_PIN_SPI1_MISO,
    BM_PIN_SPI1_MOSI,
    BM_PIN_ACC_CS,
    BM_PIN_ACC_INT1,
    BM_PIN_ACC_INT2,
    BM_PIN_I2C1_SCL,
    BM_PIN_I2C1_SDA,
    BM_PIN_CS43L22_RESET,
    BM_PIN_CAN1_RX,
    BM_PIN_CAN1_TX,
    BM_PIN_LED_GREEN,  /* LD4, PD12, TIM4_CH1 */
    BM_PIN_LED_ORANGE, /* LD3, PD13, TIM4_CH2 */
    BM_PIN_LED_RED,    /* LD5, PD14, TIM4_CH3 */
    BM_PIN_LED_BLUE,   /* LD6, PD15, TIM4_CH4 */
    BM_PIN_TIM3_IC,
    BM_PIN_POT_ADC,
    BM_PIN_BUTTON,
    BM_PIN_MCO1,
    BM_PIN_SWO,
    BM_PIN_SWDIO,
    BM_PIN_SWCLK,
    BM_PIN_TP0,
    BM_PIN_TP1,
    BM_PIN_TP2,
    BM_PIN_TP3,
    BM_PIN_STUCK_SDA,
    BM_PIN_COUNT
} bm_pin_id_t;

typedef struct {
    const char *name;
    const char *peripheral; /* owner, used by the conflict check */
    bm_gpio_cfg_t cfg;
} bm_board_pin_t;

extern const bm_board_pin_t g_bm_board_pins[BM_PIN_COUNT];

/* The configuration of one board pin. */
const bm_gpio_cfg_t *bm_board_pin(bm_pin_id_t id);

/* Check the table: each (port, pin) at most once (BM-GPIO-05). Returns the
 * index of the first duplicate, or -1 when the table is clean. Pure; the host
 * test also runs it on a deliberately broken copy. */
int bm_board_check_pins(const bm_board_pin_t *pins, size_t n);

/* Accelerometer variants by WHO_AM_I (section 4.2). */
#define BM_ACC_WHOAMI_LIS3DSH  0x3FU
#define BM_ACC_WHOAMI_LIS302DL 0x3BU

/* CS43L22 audio DAC on I2C1 (7-bit address 0x4A), held in reset on PD4. */
#define BM_CS43L22_ADDR7 0x4AU
#define BM_BME280_ADDR7  0x76U

#endif /* BM_MB997_H */
