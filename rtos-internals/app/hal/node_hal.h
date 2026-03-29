/*
 * node_hal.h - the node's hardware access that repo 1 does not provide yet.
 *
 * INTERIM: repo 1 (stm32-bare-metal) has the clock, GPIO, UART,
 * flash, CRC, MPU and crash records, but its CAN (M5), SPI and I2C (M4),
 * IWDG and RTC (M7) drivers are not written yet. These register-level shims
 * follow RM0090 and are replaced by repo 1's drivers when they land; the
 * rest of the firmware sees only this header. Listed in
 * docs/emulator-vs-hardware.md and in the repo 3 report.
 */
#ifndef NODE_HAL_H
#define NODE_HAL_H

#include <stdbool.h>
#include <stdint.h>

#include "can_frames.h"

/* ---- pins, trace and LEDs (spec 4.2) ------------------------------------ */
void hal_pins_init(void);
void hal_trace_task(uint8_t id);   /* PE8..PE10 in one BSRR write */
void hal_trace_isr(bool on);       /* PE11 with nesting */
void hal_trace_tick(void);         /* PE12 pulse */
void hal_trace_sleep(bool asleep); /* PE12 low while asleep */
void hal_marker(bool on);          /* PE13 */
enum { LED_HEARTBEAT = 1, LED_UPDATE = 2, LED_FAULT = 4, LED_TRIAL = 8 };
void hal_leds(uint32_t set, uint32_t clear);

/* ---- core ----------------------------------------------------------------- */
void hal_dwt_init(void);
uint32_t hal_cycles32(void);
uint8_t hal_reset_cause(void); /* reset_cause_t, latched and cleared at boot */
void hal_unique_id(uint8_t out[12]);
void hal_reset(uint8_t kind) __attribute__((noreturn)); /* 0x01 hard, 0x60 bootloader */
bool hal_nvic_priorities_ok(void); /* FW-OS-02 boot check against the IRQ map */

/* ---- IWDG (FW-WDG-04): prescaler 64, reload 4095 ------------------------- */
void hal_iwdg_start(void);
void hal_iwdg_kick(void);

/* ---- bxCAN1 on PD0/PD1, 500 kbit/s (BTR 0x001A0005, shared contract) ----- */
typedef void (*hal_can_rx_fn)(const can_frame_t *f, bool *woken);
/* Called in the CAN1 RX interrupt (level 6, inside the syscall band) when
 * frames reached repo 1's receive ring, or frames were dropped; may also come
 * with nothing new, so it must be idempotent. */
typedef void (*hal_can_wake_fn)(void);
int hal_can_init(uint8_t node_index, hal_can_rx_fn rx, hal_can_wake_fn wake);
int hal_can_send(const can_frame_t *f); /* 0, or -1 when the queue is full */
/* Hand every received frame to the rx callback (task context). */
uint32_t hal_can_drain(void);
bool hal_can_tx_pending(void);
uint32_t hal_can_busoff_count(void);
/* Totals since boot of received frames lost: bxCAN FIFO overruns (the
 * receive interrupt was late) and repo 1's ring drops (the task was late). */
void hal_can_rx_loss(uint32_t *fifo_overruns, uint32_t *ring_drops);

/* ---- sensor buses, polled (interim until repo 1's DMA drivers) ------------ */
int hal_acc_init(uint8_t *who_am_i);                  /* LIS3DSH 0x3F or LIS302DL 0x3B */
int hal_acc_read(int16_t *x, int16_t *y, int16_t *z); /* mg, the polled path */
/* 400 Hz with the FIFO (LIS3DSH): cb gets each watermark's samples in mg in
 * interrupt context (level 8, inside the syscall band). 0 when running,
 * -1 when the part has no FIFO (the polled 100 Hz path stays). */
#define HAL_ACC_WATERMARK 8u
typedef void (*hal_acc_fifo_fn)(const int16_t (*mg)[3], uint8_t n, bool overrun);
int hal_acc_start_fifo(hal_acc_fifo_fn cb);
/* Repo 1's stall check: re-reads when no watermark came for 50 ms plus one
 * watermark period; call from acc_task at every wake. */
void hal_acc_poll(uint32_t now_ms);
/* Quiet mode (FW-PWR-05): quiet pauses sampling (FIFO off, 100 Hz) and arms
 * the motion wake on INT2 at motion_mg; !quiet restarts the 400 Hz FIFO with
 * the consumer it had. 0, or -1 without an accelerometer. */
int hal_acc_quiet(bool quiet, uint16_t motion_mg);
/* One Stop of at most ms, waking on the RTC and the given repo 1
 * BM_WAKE_* sources; *woke_by gets the sources that woke it. Returns the
 * milliseconds slept, from the RTC calendar (0 when Stop was not entered). */
uint32_t hal_stop_sleep_ex(uint32_t ms, uint32_t sources, uint32_t *woke_by);
#define HAL_WAKE_MOTION (1u << 1) /* BM_WAKE_ACC: accelerometer INT2 on EXTI 1 */
#define HAL_WAKE_UART   (1u << 2) /* BM_WAKE_UART: USART2 RX on EXTI 3 */
#define HAL_WAKE_CAN    (1u << 5) /* BM_WAKE_CAN: CAN1 RX on EXTI 0 */
/* Repo 2's boot OK mark (SB-REC-06): RTC_BKP1R, the failed-boot counter the
 * bootloader raises on every jump into the application, back to 0. */
void hal_boot_ok(void);
/* True while the console's TX ring or shift register still holds data:
 * entering Stop now would cut the transfer (FW-PWR-04). */
bool hal_uart_busy(void);
int hal_env_init(uint8_t *chip_id, uint8_t calib_a[26], uint8_t calib_b[7]);
int hal_env_start(void); /* start a forced conversion (about 10 ms at x1) */
int hal_env_fetch(int32_t *adc_t, int32_t *adc_p, int32_t *adc_h);
/* The shared I2C1 bus is guarded by the caller's mutex (FW-ARC-06). */
void hal_i2c_set_lock(void (*lock)(void), void (*unlock)(void));

/* ---- RTC wakeup and Stop for tickless idle (FW-PWR-03) -------------------- */
void hal_rtc_init(void);
/* Sleep in Stop for up to ms, waking on the RTC or any interrupt; returns
 * the milliseconds actually slept, measured on the RTC. */
uint32_t hal_stop_sleep(uint32_t ms);

#endif
