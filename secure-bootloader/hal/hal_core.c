/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Watchdog, reset flags, backup registers, trace pins, LEDs, button, time
 * base, device signature, RNG, VREFINT and the pre-jump de-initialisation.
 * Register names from repo 1's bm_regs.h (RM0090 chapters noted inline).
 */
#include <string.h>

#include "bm_gpio.h"
#include "bm_regs.h"
#include "bm_sys.h"
#include "hal.h"
#include "tsn_layout.h"

#define SYST_CSR     (*(volatile uint32_t *)0xE000E010u)
#define SYST_RVR     (*(volatile uint32_t *)0xE000E014u)
#define SYST_CVR     (*(volatile uint32_t *)0xE000E018u)
#define NVIC_ICER(i) (*(volatile uint32_t *)(0xE000E180u + 4u * (i)))
#define NVIC_ICPR(i) (*(volatile uint32_t *)(0xE000E280u + 4u * (i)))
#define NVIC_ISER(i) (*(volatile uint32_t *)(0xE000E100u + 4u * (i)))
#define SCB_AIRCR    (*(volatile uint32_t *)0xE000ED0Cu)

/* RNG (RM0090 s24): not in repo 1's register layer at the pinned commit. */
#define RNG_CR            (*(volatile uint32_t *)0x50060800u)
#define RNG_SR            (*(volatile uint32_t *)0x50060804u)
#define RNG_DR            (*(volatile uint32_t *)0x50060808u)
#define RCC_AHB2ENR_RNGEN (1u << 6)

/* VREFINT calibration, 0x1FFF7A2A-7A2B (DS8626, "check" item): raw value
 * at VDDA = 3.3 V. If absent (0 or 0xFFFF) the typical 1.21 V is used. */
#define VREFINT_CAL    (*(volatile uint16_t *)0x1FFF7A2Au)
#define VREFINT_TYP_MV 1210u

/* repo 1 marks its calls warn_unused_result; a (void) cast does not
 * silence GCC, so results that are deliberately ignored go through this. */
#define HAL_IGNORE(x)                                                                              \
    do {                                                                                           \
        bm_err_t ign_ = (x);                                                                       \
        (void)ign_;                                                                                \
    } while (0)

extern uint32_t g_hal_hclk; /* hal_clock.c */
static volatile uint32_t g_ms;

void SysTick_Handler(void);
void SysTick_Handler(void)
{
    g_ms++;
}

static void pin_out(bm_port_t port, uint8_t pin)
{
    bm_gpio_cfg_t c = {
        port, pin, BM_GPIO_MODE_OUT, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_HIGH, BM_GPIO_PULL_NONE,
        0u,   0u};
    HAL_IGNORE(bm_gpio_config(&c));
}

void hal_init_early(void)
{
    /* SB-PROT-07: reconfigure the IWDG before anything slow. In hardware
     * watchdog mode it already runs with its reset values; in software
     * mode this starts it. /128 and reload 1000: about 4 s at a nominal
     * 32 kHz LSI, 2.7 to 7.5 s over the 17 to 47 kHz range (DS8626). */
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_START);
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_UNLOCK);
    BM_WR(BM_IWDG->PR, 5u);
    BM_WR(BM_IWDG->RLR, 1000u);
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_REFRESH);
    bm_gpio_port_clock(BM_PORT_E);
    for (uint8_t p = TP_FLASHOP; p <= TP_LAST; p++) {
        pin_out(BM_PORT_E, p);
    }
    hal_tp_toggle(TP_STAGE);
}

void hal_init(void)
{
    SYST_RVR = (g_hal_hclk / 1000u) - 1u;
    SYST_CVR = 0u;
    SYST_CSR = 7u; /* processor clock, interrupt, enable */
    bm_dwt_init();
    bm_gpio_port_clock(BM_PORT_A);
    bm_gpio_port_clock(BM_PORT_D);
    for (uint8_t p = LED_GREEN; p <= LED_BLUE; p++) {
        pin_out(BM_PORT_D, p);
    }
    bm_gpio_cfg_t btn = {
        BM_PORT_A, 0u, BM_GPIO_MODE_IN, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_LOW, BM_GPIO_PULL_NONE,
        0u,        0u};
    HAL_IGNORE(bm_gpio_config(&btn));
    BM_SET(BM_RCC->AHB2ENR, RCC_AHB2ENR_RNGEN);
    RNG_CR = 4u; /* RNGEN */
    BM_SET(BM_RCC->APB2ENR, BM_RCC_APB2ENR_ADC1EN);
    BM_SET(BM_ADC_COMMON->CCR, BM_ADC_CCR_TSVREFE);
    BM_WR(BM_ADC1->SMPR1, 7u << 21); /* channel 17, 480 cycles */
    BM_WR(BM_ADC1->SQR3, 17u);
    BM_SET(BM_ADC1->CR2, BM_ADC_CR2_ADON);
    bm_bkp_unlock();
}

void hal_tp(uint8_t pin, bool level)
{
    bm_gpio_write(BM_PORT_E, pin, level);
}

void hal_tp_toggle(uint8_t pin)
{
    bm_gpio_toggle(BM_PORT_E, pin);
}

void hal_led(uint8_t led, bool on)
{
    bm_gpio_write(BM_PORT_D, led, on);
}

bool hal_button_held(uint32_t ms)
{
    uint32_t t0 = hal_ms();
    while ((hal_ms() - t0) < ms) {
        if (!bm_gpio_read(BM_PORT_A, 0u)) {
            return false; /* B1 is active high (UM1472) */
        }
    }
    return true;
}

void hal_iwdg_kick(void)
{
    BM_WR(BM_IWDG->KR, BM_IWDG_KEY_REFRESH);
}

uint32_t hal_reset_flags(void)
{
    uint32_t csr = BM_RD(BM_RCC->CSR);
    BM_SET(BM_RCC->CSR, BM_RCC_CSR_RMVF); /* flags accumulate until cleared */
    return csr;
}

bool hal_standby_flag(void)
{
    /* PWR_CSR (RM0090 s5.4.2) bit 1 SBF. Reads 0 while the PWR clock is
     * off, which is also "not from standby" for this bootloader. */
    return ((*(volatile uint32_t *)0x40007004u) & (1u << 1)) != 0u;
}

uint32_t hal_bkp_read(uint8_t idx)
{
    return bm_bkp_read(idx);
}

void hal_bkp_write(uint8_t idx, uint32_t value)
{
    bm_bkp_write(idx, value);
}

uint32_t hal_ms(void)
{
    return g_ms;
}

uint32_t hal_cycles(void)
{
    return bm_dwt_cycles();
}

void hal_delay_ms(uint32_t ms)
{
    uint32_t t0 = hal_ms();
    while ((hal_ms() - t0) < ms) {
        hal_iwdg_kick();
    }
}

const uint8_t *hal_map(uint32_t addr)
{
    return (const uint8_t *)(uintptr_t)addr;
}

uint32_t hal_optcr(void)
{
    return BM_RD(BM_FLASHIF->OPTCR);
}

void hal_uid(uint8_t out[12])
{
    (void)memcpy(out, (const void *)(uintptr_t)TSN_UID_BASE, 12u);
}

uint16_t hal_flash_kb(void)
{
    return *(volatile const uint16_t *)(uintptr_t)TSN_FLASH_SIZE_REG;
}

uint32_t hal_vdd_mv(void)
{
    uint32_t raw = 0u;
    BM_CLR(BM_ADC1->SR, BM_ADC_SR_EOC);
    BM_SET(BM_ADC1->CR2, BM_ADC_CR2_SWSTART);
    for (uint32_t i = 0u; i < 100000u; i++) {
        if ((BM_RD(BM_ADC1->SR) & BM_ADC_SR_EOC) != 0u) {
            raw = BM_RD(BM_ADC1->DR) & 0xFFFu;
            break;
        }
    }
    if (raw == 0u) {
        return 0u; /* no conversion: treated as too low (fail safe) */
    }
    uint32_t cal = VREFINT_CAL;
    if ((cal == 0u) || (cal == 0xFFFFu)) {
        return (VREFINT_TYP_MV * 4095u) / raw;
    }
    return (3300u * cal) / raw;
}

void hal_rng_fill(uint8_t *buf, size_t n)
{
    size_t i = 0u;
    while (i < n) {
        uint32_t guard = 10000u;
        while (((RNG_SR & 1u) == 0u) && (guard != 0u)) {
            guard--;
        }
        uint32_t v = RNG_DR ^ hal_cycles();
        for (uint32_t k = 0u; (k < 4u) && (i < n); k++) {
            buf[i++] = (uint8_t)(v >> (8u * k));
        }
    }
}

uint8_t fih_rand8(void);
uint8_t fih_rand8(void)
{
    uint8_t b;
    hal_rng_fill(&b, 1u);
    return b;
}

void hal_deinit(void)
{
    SYST_CSR = 0u;
    for (uint32_t i = 0u; i < 3u; i++) {
        NVIC_ICER(i) = 0xFFFFFFFFu; /* 82 lines: three registers */
        NVIC_ICPR(i) = 0xFFFFFFFFu;
    }
    RNG_CR = 0u;
    BM_CLR(BM_RCC->AHB2ENR, RCC_AHB2ENR_RNGEN);
    BM_CLR(BM_ADC1->CR2, BM_ADC_CR2_ADON);
    bm_rcc_reset(&BM_RCC->APB2RSTR, BM_RCC_APB2ENR_ADC1EN);
    BM_CLR(BM_RCC->APB2ENR, BM_RCC_APB2ENR_ADC1EN);
    bm_rcc_reset(&BM_RCC->APB1RSTR, BM_RCC_APB1RSTR_CAN1RST);
    for (uint8_t p = TP_FLASHOP; p <= TP_LAST; p++) {
        hal_tp(p, false);
    }
    /* ADR-12: HSI on, switch SYSCLK to HSI, PLL off, prescalers 1. */
    BM_SET(BM_RCC->CR, BM_RCC_CR_HSION);
    while ((BM_RD(BM_RCC->CR) & BM_RCC_CR_HSIRDY) == 0u) {
    }
    BM_WR(BM_RCC->CFGR, 0u);
    while ((BM_RD(BM_RCC->CFGR) & (3u << 2)) != 0u) {
    }
    BM_CLR(BM_RCC->CR, BM_RCC_CR_PLLON | BM_RCC_CR_HSEON | BM_RCC_CR_CSSON);
}

_Noreturn void hal_reset(void)
{
    __asm volatile("dsb");
    SCB_AIRCR = 0x05FA0004u; /* VECTKEY | SYSRESETREQ */
    __asm volatile("dsb");
    for (;;) {
    }
}
