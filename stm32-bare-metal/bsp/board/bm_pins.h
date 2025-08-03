/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Pin configuration types (RM0090 GPIO chapter). They live in the BSP so the
 * board pin table can be plain data; drivers/gpio applies a configuration.
 */
#ifndef BM_PINS_H
#define BM_PINS_H

#include <stdint.h>

typedef enum {
    BM_PORT_A = 0,
    BM_PORT_B,
    BM_PORT_C,
    BM_PORT_D,
    BM_PORT_E,
    BM_PORT_F,
    BM_PORT_G,
    BM_PORT_H,
    BM_PORT_I,
    BM_PORT_COUNT
} bm_port_t;

typedef enum {
    BM_GPIO_MODE_IN = 0,
    BM_GPIO_MODE_OUT = 1,
    BM_GPIO_MODE_AF = 2,
    BM_GPIO_MODE_ANALOG = 3
} bm_gpio_mode_t;

typedef enum { BM_GPIO_PUSHPULL = 0, BM_GPIO_OPENDRAIN = 1 } bm_gpio_otype_t;

typedef enum {
    BM_GPIO_SPEED_LOW = 0,
    BM_GPIO_SPEED_MEDIUM = 1,
    BM_GPIO_SPEED_HIGH = 2,
    BM_GPIO_SPEED_VERYHIGH = 3
} bm_gpio_speed_t;

typedef enum { BM_GPIO_PULL_NONE = 0, BM_GPIO_PULL_UP = 1, BM_GPIO_PULL_DOWN = 2 } bm_gpio_pull_t;

typedef struct {
    bm_port_t port;        /* BM_PORT_A to BM_PORT_I */
    uint8_t pin;           /* 0 to 15 */
    bm_gpio_mode_t mode;   /* IN, OUT, AF, ANALOG */
    bm_gpio_otype_t otype; /* PUSHPULL, OPENDRAIN */
    bm_gpio_speed_t speed; /* LOW, MEDIUM, HIGH, VERYHIGH */
    bm_gpio_pull_t pull;   /* NONE, UP, DOWN */
    uint8_t af;            /* 0 to 15 */
    uint8_t initial;       /* output level set before MODER changes */
} bm_gpio_cfg_t;

#endif /* BM_PINS_H */
