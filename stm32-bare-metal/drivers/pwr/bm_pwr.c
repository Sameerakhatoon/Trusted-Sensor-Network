/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_pwr.h"

#include <stddef.h>

#include "bm_clock.h"
#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_exti.h"
#include "bm_gpio.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"
#include "irq_prio.h"
#include "mb997.h"

static bm_pwr_stats_t s_stats;
static bm_pwr_pvd_cb_t s_pvd_cb;
static void *s_pvd_ctx;
static volatile bool s_pvd_low;
static bm_pwr_trace_fn_t s_tr_before;
static bm_pwr_trace_fn_t s_tr_after;
static bm_pwr_trace_fn_t s_tr_restored;

void bm_pwr_set_stop_trace(bm_pwr_trace_fn_t before_wfi, bm_pwr_trace_fn_t after_wfi, bm_pwr_trace_fn_t clocks_restored)
{
    s_tr_before = before_wfi;
    s_tr_after = after_wfi;
    s_tr_restored = clocks_restored;
}

void bm_pwr_sleep(bool sleep_on_exit)
{
    BM_CLR(BM_SCB->SCR, BM_SCB_SCR_SLEEPDEEP);
    if (sleep_on_exit) {
        BM_SET(BM_SCB->SCR, BM_SCB_SCR_SLEEPONEXIT);
    } else {
        BM_CLR(BM_SCB->SCR, BM_SCB_SCR_SLEEPONEXIT);
    }
    s_stats.sleeps++;
    bm_dsb();
    bm_wfi();
}

/* Weak hooks: the application flushes the UART, waits for the IWDG
 * registers, gates clocks; after wake it restores what it needs. */
__attribute__((weak)) void bm_pwr_before_stop(void)
{
}

__attribute__((weak)) void bm_pwr_after_stop(void)
{
}

static uint32_t wake_lines(uint32_t mask)
{
    uint32_t lines = 0U;
    if ((mask & (uint32_t)BM_WAKE_RTC) != 0U) {
        lines |= BM_BIT(22);
    }
    if ((mask & (uint32_t)BM_WAKE_ACC) != 0U) {
        lines |= BM_BIT(1);
    }
    if ((mask & (uint32_t)BM_WAKE_UART) != 0U) {
        lines |= BM_BIT(3);
    }
    if ((mask & (uint32_t)BM_WAKE_ALARM) != 0U) {
        lines |= BM_BIT(17);
    }
    if ((mask & (uint32_t)BM_WAKE_CAN) != 0U) {
        lines |= BM_BIT(0);
    }
    return lines;
}

/* Route the pin wake sources through SYSCFG and EXTI for one Stop
 * (BM-PWR-03, docs/hw/pinmap.md): the accelerometer motion output INT2 on
 * PE1 (EXTI 1, rising) and the USART2 RX line on PA3 (EXTI 3, falling, the
 * start bit; the pin stays in its UART alternate function, which the EXTI
 * input still sees). Returns the EXTI lines armed here, to release after
 * the wake so normal UART traffic does not keep raising EXTI 3. */
static bm_err_t arm_pin(bm_pin_id_t id, bm_exti_edge_t edge, bool make_input, uint32_t *armed, uint8_t *line)
{
    const bm_gpio_cfg_t *pin = bm_board_pin(id);
    bm_err_t err = make_input ? bm_gpio_config(pin) : BM_OK; /* undo a park in analog mode */
    if (err == BM_OK) {
        err = bm_exti_config(pin->pin, pin->port, edge, NULL, NULL);
    }
    if (err == BM_OK) {
        *armed |= BM_BIT(pin->pin);
    }
    *line = pin->pin;
    return err;
}

/* A pin source already at its active level: the edge may have come while
 * the core was awake (between two Stops, when arming clears the stale
 * pending bit), and a latched source will not make another one. */
static bool pin_active(bm_pin_id_t id, bool active_high)
{
    const bm_gpio_cfg_t *pin = bm_board_pin(id);
    return bm_gpio_read(pin->port, pin->pin) == active_high;
}

static uint32_t pins_already_active(uint32_t mask)
{
    uint32_t by = 0U;
    if (((mask & (uint32_t)BM_WAKE_ACC) != 0U) && pin_active(BM_PIN_ACC_INT2, true)) {
        by |= (uint32_t)BM_WAKE_ACC; /* INT2 latched high: motion seen */
    }
    if (((mask & (uint32_t)BM_WAKE_UART) != 0U) && pin_active(BM_PIN_USART2_RX, false)) {
        by |= (uint32_t)BM_WAKE_UART; /* RX low: a start bit is under way */
    }
    if (((mask & (uint32_t)BM_WAKE_CAN) != 0U) && pin_active(BM_PIN_CAN1_RX, false)) {
        by |= (uint32_t)BM_WAKE_CAN; /* RX dominant: a frame is on the bus */
    }
    return by;
}

static void release_pins(uint32_t armed)
{
    for (uint8_t line = 0U; line < 16U; line++) {
        if ((armed & BM_BIT(line)) != 0U) {
            bm_exti_release(line);
        }
    }
}

bm_err_t bm_pwr_stop(const bm_pwr_stop_cfg_t *cfg, uint32_t *woke_by)
{
    if ((cfg == NULL) || (cfg->wake_mask == 0U)) {
        return BM_ERR_BADARG; /* never enter Stop with no way out */
    }
    bm_pwr_before_stop();
    uint32_t armed = 0U;
    bm_err_t aerr = BM_OK;
    uint8_t line = 0U;
    if ((cfg->wake_mask & (uint32_t)BM_WAKE_ACC) != 0U) {
        aerr = arm_pin(BM_PIN_ACC_INT2, BM_EXTI_RISING, true, &armed, &line);
        if (aerr == BM_OK) {
            aerr = bm_exti_irq_enable(line, BM_PRIO_SENSOR);
        }
    }
    if ((aerr == BM_OK) && ((cfg->wake_mask & (uint32_t)BM_WAKE_UART) != 0U)) {
        aerr = arm_pin(BM_PIN_USART2_RX, BM_EXTI_FALLING, false, &armed, &line);
        if (aerr == BM_OK) {
            aerr = bm_exti_irq_enable(line, BM_PRIO_UART_RX);
        }
    }
    bm_exti_owner_t lent = {0U, 0xFFU, BM_EXTI_RISING, false, NULL, NULL};
    bool can_armed = false;
    if ((aerr == BM_OK) && ((cfg->wake_mask & (uint32_t)BM_WAKE_CAN) != 0U)) {
        const bm_gpio_cfg_t *pin = bm_board_pin(BM_PIN_CAN1_RX); /* stays in its CAN alternate function */
        aerr = bm_exti_handover(pin->pin, pin->port, BM_EXTI_FALLING, &lent);
        can_armed = aerr == BM_OK;
        if (can_armed) {
            aerr = bm_exti_irq_enable(pin->pin, BM_PRIO_SENSOR);
        }
    }
    const uint32_t early = (aerr == BM_OK) ? pins_already_active(cfg->wake_mask) : 0U;
    if ((aerr != BM_OK) || (early != 0U)) {
        if (can_armed) {
            bm_exti_restore(&lent);
        }
        release_pins(armed);
        if (aerr == BM_OK) {
            /* Woken before sleeping: report it, do not wait for an edge
             * that already happened. */
            s_stats.last_wake = early;
            if (woke_by != NULL) {
                *woke_by = early;
            }
            bm_pwr_after_stop();
        }
        return aerr;
    }
    const uint32_t lines = wake_lines(cfg->wake_mask);
    /* Clear stale pending wake-up flags of the enabled sources. */
    BM_WR(BM_EXTI->PR, lines);
    BM_SET(BM_PWR->CR, BM_PWR_CR_CWUF);

    uint32_t cr = BM_RD(BM_PWR->CR) & ~(BM_PWR_CR_PDDS | BM_PWR_CR_LPDS | BM_PWR_CR_FPDS);
    if (cfg->low_power_regulator) {
        cr |= BM_PWR_CR_LPDS;
    }
    if (cfg->flash_power_down) {
        cr |= BM_PWR_CR_FPDS;
    }
    BM_WR(BM_PWR->CR, cr);

    /* ES0182 2.2.3: with DBG_STOP set, SysTick would wake the core. */
    const uint32_t systick = BM_RD(BM_SYSTICK->CTRL);
    BM_CLR(BM_SYSTICK->CTRL, BM_SYSTICK_CTRL_TICKINT);
    BM_SET(BM_SCB->SCR, BM_SCB_SCR_SLEEPDEEP);
    s_stats.stops++;
    /* PRIMASK set: a pending interrupt still ends WFI, but its handler waits
     * until the clocks are restored and the wake source has been read. Without
     * this the RTC wake-up handler cleared EXTI PR22 before the driver looked,
     * and every wake reported no source (found in Renode, RN-PWR-01). */
    const uint32_t prim = bm_crit_enter_all();
    if (s_tr_before != NULL) {
        s_tr_before();
    }
    bm_dsb();
    bm_wfi();
    if (s_tr_after != NULL) {
        s_tr_after();
    }
    BM_CLR(BM_SCB->SCR, BM_SCB_SCR_SLEEPDEEP);

    /* Woken on HSI: restore HSE, PLL and the bus clocks (BM-CLK-07). */
    const bm_err_t err = bm_clock_restore_after_stop();
    if (s_tr_restored != NULL) {
        s_tr_restored();
    }
    const uint32_t pr = BM_RD(BM_EXTI->PR) & lines;
    BM_WR(BM_SYSTICK->CTRL, systick);
    if (can_armed) {
        /* Give EXTI 0 back to its owner before interrupts run (BM_WAKE_CAN). */
        bm_exti_restore(&lent);
    }
    /* A latched source that rose while the core slept (an edge lost to the
     * clock restart, or raised before the Stop and never read) is served
     * once; the lines armed for this Stop only are released below. */
    bm_exti_replay_active(0xFFFFU & ~armed);
    bm_crit_exit_all(prim);
    uint32_t by = 0U;
    if ((pr & BM_BIT(22)) != 0U) {
        by |= (uint32_t)BM_WAKE_RTC;
    }
    if ((pr & BM_BIT(1)) != 0U) {
        by |= (uint32_t)BM_WAKE_ACC;
    }
    if ((pr & BM_BIT(3)) != 0U) {
        by |= (uint32_t)BM_WAKE_UART;
    }
    if ((pr & BM_BIT(17)) != 0U) {
        by |= (uint32_t)BM_WAKE_ALARM;
    }
    if (((cfg->wake_mask & (uint32_t)BM_WAKE_CAN) != 0U) && ((pr & BM_BIT(0)) != 0U)) {
        by |= (uint32_t)BM_WAKE_CAN;
    }
    s_stats.last_wake = by;
    if (woke_by != NULL) {
        *woke_by = by;
    }
    release_pins(armed);
    bm_pwr_after_stop();
    return err;
}

_Noreturn void bm_pwr_standby(uint32_t wake_mask)
{
    bm_irq_disable();
    bm_bkp_unlock();
    /* 1. Disable every wake-up source. */
    BM_CLR(BM_PWR->CSR, BM_PWR_CSR_EWUP);
    BM_WR(BM_RTC->WPR, 0xCAU);
    BM_WR(BM_RTC->WPR, 0x53U);
    const uint32_t rtc_cr = BM_RD(BM_RTC->CR);
    BM_CLR(BM_RTC->CR, BM_RTC_CR_WUTIE | BM_RTC_CR_ALRAIE);
    /* 2. Clear the flags: WUF through CWUF, and the RTC flags. */
    BM_SET(BM_PWR->CR, BM_PWR_CR_CWUF);
    BM_WR(BM_RTC->ISR, BM_RD(BM_RTC->ISR) & ~(BM_RTC_ISR_WUTF | BM_RTC_ISR_ALRAF));
    /* 3. Re-enable the chosen sources. */
    if ((wake_mask & (uint32_t)BM_WAKE_RTC) != 0U) {
        BM_SET(BM_RTC->CR, rtc_cr & BM_RTC_CR_WUTIE);
    }
    if ((wake_mask & (uint32_t)BM_WAKE_ALARM) != 0U) {
        BM_SET(BM_RTC->CR, rtc_cr & BM_RTC_CR_ALRAIE);
    }
    BM_WR(BM_RTC->WPR, 0xFFU);
    if ((wake_mask & (uint32_t)BM_WAKE_WKUP_PIN) != 0U) {
        BM_SET(BM_PWR->CSR, BM_PWR_CSR_EWUP);
    }
    /* 4. Standby: SLEEPDEEP and PDDS, then WFI. */
    BM_SET(BM_PWR->CR, BM_PWR_CR_PDDS);
    BM_SET(BM_SCB->SCR, BM_SCB_SCR_SLEEPDEEP);
    bm_dsb();
    for (;;) {
        bm_wfi();
    }
}

bool bm_pwr_woke_from_standby(void)
{
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_PWREN);
    const bool sbf = (BM_RD(BM_PWR->CSR) & BM_PWR_CSR_SBF) != 0U;
    if (sbf) {
        BM_SET(BM_PWR->CR, BM_PWR_CR_CSBF);
    }
    return sbf;
}

bm_err_t bm_pwr_pvd_enable(uint8_t pls, bm_pwr_pvd_cb_t cb, void *ctx)
{
    if (pls > 7U) {
        return BM_ERR_BADARG;
    }
    s_pvd_cb = cb;
    s_pvd_ctx = ctx;
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_PWREN);
    BM_MOD(BM_PWR->CR, BM_PWR_CR_PLS_Msk, BM_FIELD(pls, BM_PWR_CR_PLS_Pos));
    BM_SET(BM_PWR->CR, BM_PWR_CR_PVDE);
    /* PVDO = 1 when VDD is below the threshold, so a falling supply is a
     * rising PVD output (RM0090 PVD): trigger on the rising EXTI 16 edge. */
    bm_err_t err = bm_exti_config_internal(BM_EXTI_LINE_PVD, BM_EXTI_RISING);
    if (err == BM_OK) {
        err = bm_nvic_enable_rtos(BM_IRQ_PVD, BM_PRIO_PVD);
    }
    return err;
}

bool bm_pwr_pvd_low(void)
{
    return s_pvd_low;
}

void PVD_IRQHandler(void);
void PVD_IRQHandler(void)
{
    bm_exti_clear(BM_EXTI_LINE_PVD);
    s_pvd_low = (BM_RD(BM_PWR->CSR) & BM_PWR_CSR_PVDO) != 0U;
    s_stats.pvd_events++;
    if (s_pvd_cb != NULL) {
        s_pvd_cb(s_pvd_ctx);
    }
    bm_dsb();
}

void bm_pwr_debug_lowpower(bool keep_debug)
{
    const uint32_t bits = BM_DBGMCU_CR_DBG_SLEEP | BM_DBGMCU_CR_DBG_STOP | BM_DBGMCU_CR_DBG_STANDBY;
    if (keep_debug) {
        BM_SET(BM_DBGMCU->CR, bits);
    } else {
        BM_CLR(BM_DBGMCU->CR, bits);
    }
}

void bm_pwr_get_stats(bm_pwr_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}
