/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Low-power modes and the programmable voltage detector (sections 6.21 and
 * 6.23, RM0090 PWR chapter, AN4365).
 *
 * Sleep: WFI with SLEEPDEEP = 0. Stop: SLEEPDEEP = 1, PDDS = 0, optional
 * low-power regulator (LPDS) and flash power-down (FPDS); the core wakes on
 * HSI, so the clock tree is restored after WFI. Standby: SLEEPDEEP = 1,
 * PDDS = 1; wake-up is a reset, detected at boot through PWR_CSR SBF.
 *
 * Standby entry order is the ES0182 2.2.6 workaround for several wake-up
 * sources: disable every source, clear the flags (CWUF and the RTC flags),
 * re-enable the chosen sources, then SLEEPDEEP and PDDS, then WFI.
 *
 * Debugging with DBG_STOP set lets SysTick wake the core from Stop
 * (ES0182 2.2.3): Stop entry masks the SysTick interrupt while it sleeps.
 * Release builds clear DBG_SLEEP, DBG_STOP and DBG_STANDBY because debug
 * support keeps clocks running and distorts current (BM-PWR-06).
 */
#ifndef BM_PWR_H
#define BM_PWR_H

#include <stdbool.h>
#include <stdint.h>

#include "bm_err.h"

typedef enum {
    BM_WAKE_NONE = 0,
    BM_WAKE_RTC = 1 << 0,      /* RTC wake-up timer, EXTI 22 */
    BM_WAKE_ACC = 1 << 1,      /* accelerometer motion, EXTI 1 on PE1 */
    BM_WAKE_UART = 1 << 2,     /* USART2 RX line edge, EXTI 3 on PA3 */
    BM_WAKE_WKUP_PIN = 1 << 3, /* PA0 WKUP (Standby only) */
    BM_WAKE_ALARM = 1 << 4,    /* RTC alarm A, EXTI 17 */
    /* CAN1 RX line edge, EXTI 0 on PD0, time-shared with the accelerometer
     * INT1 (PE0): for the length of the Stop, EXTI 0 is lent to PD0
     * (falling edge, the start of frame) and given back to PE0 with its
     * callback before interrupts are enabled again, whatever woke the
     * core. INT1 data-ready and FIFO watermark interrupts are not seen
     * during the Stop (SPI and DMA are stopped anyway, and the motion wake
     * stays on INT2, EXTI 1); a latched INT1 that rose meanwhile is served
     * once on the way out (bm_exti_restore). The frame that wakes the core is
     * lost: bxCAN has no clock until the clock tree is restored. */
    BM_WAKE_CAN = 1 << 5,
} bm_wake_src_t;

typedef struct {
    bool low_power_regulator; /* LPDS */
    bool flash_power_down;    /* FPDS */
    uint32_t wake_mask;       /* bm_wake_src_t bits */
} bm_pwr_stop_cfg_t;

typedef struct {
    uint32_t sleeps;
    uint32_t stops;
    uint32_t pvd_events;
    uint32_t last_wake;
} bm_pwr_stats_t;

void bm_pwr_sleep(bool sleep_on_exit);
/* Enters Stop, restores the clock tree after wake-up, and reports which
 * source woke it in *woke_by. The caller flushes the UART before and
 * resynchronises the RTC shadow registers after (bm_uart_flush,
 * bm_rtc_resync). Pin sources (BM_WAKE_ACC, BM_WAKE_UART, BM_WAKE_CAN) are
 * armed for this Stop only; a pin source that is already at its active
 * level when armed (INT2 high, RX low) is reported at once without
 * entering Stop, because its edge may have come while the core was awake
 * and a latched source will not make another. */
bm_err_t bm_pwr_stop(const bm_pwr_stop_cfg_t *cfg, uint32_t *woke_by) BM_MUST_CHECK;
_Noreturn void bm_pwr_standby(uint32_t wake_mask);
/* True when this boot is a wake from Standby (SBF); clears SBF (BM-PWR-05). */
bool bm_pwr_woke_from_standby(void);

/* PVD on EXTI 16, falling supply (BM-RST-03). The callback runs in the
 * interrupt (priority 13): it should set a flag and stop new flash work. */
typedef void (*bm_pwr_pvd_cb_t)(void *ctx);
bm_err_t bm_pwr_pvd_enable(uint8_t pls, bm_pwr_pvd_cb_t cb, void *ctx) BM_MUST_CHECK;
bool bm_pwr_pvd_low(void);

/* Debug bits in DBGMCU_CR (BM-PWR-06). */
void bm_pwr_debug_lowpower(bool keep_debug);

void bm_pwr_get_stats(bm_pwr_stats_t *out);
/* Hooks the Stop path uses, overridable by the board or application. */
void bm_pwr_before_stop(void);
void bm_pwr_after_stop(void);
/* Optional trace calls for logic-analyzer captures of Stop (LA-PWR-01):
 * before_wfi runs with interrupts masked just before WFI, after_wfi right
 * after it (still on the HSI), clocks_restored once the clock tree is back.
 * Each is a short pin write; NULL disables it. */
typedef void (*bm_pwr_trace_fn_t)(void);
void bm_pwr_set_stop_trace(bm_pwr_trace_fn_t before_wfi, bm_pwr_trace_fn_t after_wfi,
                           bm_pwr_trace_fn_t clocks_restored);

/* PWR_CR PLS[2:0] PVD level selection, nominal levels as RM0090 names them
 * (RM0090 section 5.4.1, "PWR power control register (PWR_CR)", PLS[2:0]). The real
 * thresholds are in DS8626 Table 19 and sit above the nominal ones: PLS =
 * 101 falls at 2.84 V typical and 110 at 2.93 V (docs/hw/ds8626-values.md). */
#define BM_PWR_PLS_2V0 0U
#define BM_PWR_PLS_2V1 1U
#define BM_PWR_PLS_2V3 2U
#define BM_PWR_PLS_2V5 3U
#define BM_PWR_PLS_2V6 4U
#define BM_PWR_PLS_2V7 5U
#define BM_PWR_PLS_2V8 6U
#define BM_PWR_PLS_2V9 7U
/* Threshold the firmware uses (BM-RST-03): PLS = 101, 2.84 V falling
 * typical. The spec's "2.9 V nominal" is PLS = 111 in RM0090's table, whose
 * real threshold is above PLS = 110's 2.93 V, too close to the supply to
 * leave a margin; 101 is the highest level that still sits above BOR
 * level 3 (2.83 V falling typical). */
#define BM_PWR_PLS_FW BM_PWR_PLS_2V7

#endif /* BM_PWR_H */
