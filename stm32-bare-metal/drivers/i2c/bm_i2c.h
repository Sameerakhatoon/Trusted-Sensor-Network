/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I2C1 master with timeouts, NACK handling and bus recovery (section 6.13,
 * RM0090 I2C chapter, NXP UM10204 bus clear).
 *
 * Interrupt-driven state machine (ADR-007): event and error interrupts at
 * priority 5 so the 1-byte and 2-byte read windows are met. Every transfer
 * has a deadline checked from the 1 ms time base (bm_i2c_tick), so a hung
 * peripheral that stops interrupting is still caught.
 *
 * Errata handled (ES0182 Rev 18): 2.10.1 spurious BERR in master mode is
 * cleared, counted and the transfer continues; 2.10.3 a misplaced STOP that
 * prevents START is cleared by SWRST, the first rung of the recovery ladder;
 * 2.10.4 Standard mode runs at 87.9 kHz, below the 88 kHz limit.
 *
 * Recovery ladder (BM-I2C-08): 1 SWRST; 2 if a line is still low or BUSY is
 * set, the 9-clock bus clear and a STOP; 3 RCC peripheral reset and full
 * re-initialisation; 4 give up with BM_ERR_BUS, mark the bus faulted and
 * retry from step 1 after 100 ms, doubling to 5 s.
 */
#ifndef BM_I2C_H
#define BM_I2C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"
#include "bm_pins.h"

typedef enum { BM_I2C_STANDARD_88K = 0, BM_I2C_FAST_400K = 1 } bm_i2c_speed_t;

typedef struct {
    uint8_t addr7;
    const uint8_t *wr;
    size_t wr_len;
    uint8_t *rd;
    size_t rd_len;       /* rd_len > 0 with wr_len > 0: repeated START */
    uint32_t timeout_ms; /* 0: 10 ms + 100 us per byte */
} bm_i2c_xfer_t;

typedef void (*bm_i2c_cb_t)(bm_err_t status, void *ctx);

typedef struct {
    uint32_t transfers;
    uint32_t nacks;
    uint32_t timeouts;
    uint32_t berr;
    uint32_t arlo;
    uint32_t ovr;
    uint32_t swrst_recoveries;
    uint32_t bus_clears;
    uint32_t rcc_resets;
    uint32_t give_ups;
    uint32_t busy_rejects;
    uint32_t data_nack_accepted; /* bytes accepted before the last data NACK */
    uint8_t faulted;
} bm_i2c_stats_t;

/* Pin hooks so the bus clear is host-testable (BM-I2C-09). */
typedef struct {
    void (*scl)(bool high);
    void (*sda)(bool high);
    bool (*scl_in)(void);
    bool (*sda_in)(void);
    void (*delay_us)(uint32_t us);
} bm_i2c_pins_t;

/* Board description: the two pins and their alternate function. */
typedef struct {
    bm_port_t scl_port;
    uint8_t scl_pin;
    bm_port_t sda_port;
    uint8_t sda_pin;
    uint8_t af;
} bm_i2c_board_t;

/* Pure (UT-I2C-01): CCR and TRISE from the PCLK1 frequency in MHz.
 * Fast 400 kHz: CCR = PCLK1 / (3 x 400 kHz), F/S = 1, DUTY = 0, TRISE =
 * 300 ns x PCLK1 + 1. Standard: CCR = ceil(PCLK1 / (2 x 88 kHz)), TRISE =
 * 1000 ns x PCLK1 + 1 (RM0090 I2C_CCR and I2C_TRISE). */
bm_err_t bm_i2c_timing(uint32_t pclk1_mhz, bm_i2c_speed_t speed, uint32_t *ccr, uint32_t *trise);

void bm_i2c_set_board(const bm_i2c_board_t *board);
bm_err_t bm_i2c_init(bm_i2c_speed_t speed) BM_MUST_CHECK;
bm_err_t bm_i2c_xfer_async(const bm_i2c_xfer_t *x, bm_i2c_cb_t cb, void *ctx) BM_MUST_CHECK;
/* Blocking wrapper; takes the lock hooks around the transfer (BM-I2C-12). */
bm_err_t bm_i2c_xfer(const bm_i2c_xfer_t *x) BM_MUST_CHECK;
bm_err_t bm_i2c_recover(void) BM_MUST_CHECK;
void bm_i2c_get_stats(bm_i2c_stats_t *out);
void bm_i2c_set_lock_hooks(void (*lock)(void), void (*unlock)(void));
bool bm_i2c_busy(void);

/* 9-clock bus clear (BM-I2C-09): with both lines released, SCL low for more
 * than 1 ms means a stuck clock (BM_ERR_SCL_STUCK, no pulses); otherwise
 * pulse SCL while SDA is low, at most 9 times, then a STOP. Returns BM_OK when
 * SDA is free afterwards, BM_ERR_BUS if a slave still holds it. */
bm_err_t bm_i2c_bus_clear(const bm_i2c_pins_t *p);

/* 1 ms tick from the time base: deadlines and the faulted-bus back-off. */
void bm_i2c_tick(uint32_t now_ms);
/* Interrupt bodies, exported for host tests. */
void bm_i2c_ev_isr(void);
void bm_i2c_er_isr(void);

/* Back-off after a give-up: 100 ms doubling to 5 s (pure, UT-I2C-03). */
uint32_t bm_i2c_backoff_ms(uint32_t attempt);

#endif /* BM_I2C_H */
