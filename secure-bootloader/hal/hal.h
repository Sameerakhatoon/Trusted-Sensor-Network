/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Thin hardware adapter of the bootloader (spec s5.3). Nothing above hal/
 * touches a register. Where repo 1 (stm32-bare-metal) has a driver, hal/
 * wraps it (flash, UART, GPIO, backup registers, DWT); where repo 1's
 * driver directory is still empty at the pinned commit (bxCAN, IWDG, RNG,
 * ADC), hal/ holds a small local shim over repo 1's register definitions,
 * listed in docs/emulator-vs-hardware.md, to be replaced by repo 1's
 * driver when it lands.
 */
#ifndef TSN_HAL_H
#define TSN_HAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flash_if.h"
#include "isotp.h"
#include "otp_counter.h"

/* Trace pins on port E (spec s4.2): toggled at stage boundaries, high
 * around flash operations and verification, a pulse before the jump. */
#define TP_FLASHOP 7u
#define TP_STAGE   8u
#define TP_VERIFY  9u
#define TP_JUMP    10u
#if defined(TSN_HIL_HOOKS) && (TSN_HIL_HOOKS != 0)
#define TP_AUX     11u /* fw-hil: FLASH_SR.BSY mirror for LA-03 */
#define TP_LAST    TP_AUX
#else
#define TP_LAST    TP_JUMP
#endif

#define LED_GREEN  12u /* PD12 normal boot */
#define LED_ORANGE 13u /* PD13 trial boot */
#define LED_RED    14u /* PD14 recovery (blinking) */
#define LED_BLUE   15u /* PD15 programming session */

void hal_init_early(void);           /* IWDG first (SB-PROT-07), trace pins */
void hal_init(void);                 /* time base, UART, flash, RNG, ADC */
void hal_tp(uint8_t pin, bool level);
void hal_tp_toggle(uint8_t pin);
void hal_led(uint8_t led, bool on);
bool hal_button_held(uint32_t ms);   /* PA0 held for at least ms */

void hal_iwdg_kick(void);
uint32_t hal_reset_flags(void);      /* RCC_CSR, then cleared with RMVF */
uint32_t hal_bkp_read(uint8_t idx);
bool hal_standby_flag(void); /* PWR_CSR.SBF: woken from standby */
void hal_bkp_write(uint8_t idx, uint32_t value);

uint32_t hal_ms(void);
uint32_t hal_cycles(void);
void hal_delay_ms(uint32_t ms);

const bs_flash_if_t *hal_flash_if(void);
const otp_if_t *hal_otp_if(void);
const uint8_t *hal_map(uint32_t addr);
uint32_t hal_optcr(void);

void hal_uid(uint8_t out[12]);
uint16_t hal_flash_kb(void);
uint32_t hal_vdd_mv(void);           /* VREFINT measurement (SB-WDG-02) */
void hal_rng_fill(uint8_t *buf, size_t n);

/* UART link bytes (USART2, repo 1's DMA driver). */
void hal_uart_start(void (*rx)(const uint8_t *d, size_t n, void *ctx), void *ctx);
void hal_uart_write(const uint8_t *d, size_t n);
void hal_uart_poll(void);
bool hal_uart_tx_idle(void);

/* bxCAN (CAN1 on PD0/PD1, 500 kbit/s, polled TX, FIFO0 interrupt RX). */
void hal_can_start(uint32_t rx_id, uint32_t func_id);
const can_if_t *hal_can_if(void);
bool hal_can_rx(can_frame_t *f);
uint32_t hal_can_overruns(void);
uint32_t hal_can_busoff(void);
bool hal_can_tx_idle(void);

/* Before the jump (SB-HO-02): peripherals off, NVIC clear, HSI clock. */
void hal_deinit(void);
_Noreturn void hal_reset(void);

#endif /* TSN_HAL_H */
