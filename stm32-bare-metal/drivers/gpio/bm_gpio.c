/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_gpio.h"

#include "bm_sys.h"

void bm_gpio_port_clock(bm_port_t port)
{
    bm_rcc_enable(&BM_RCC->AHB1ENR, BM_BIT((uint32_t)port + BM_RCC_AHB1ENR_GPIOAEN_Pos));
}

bm_err_t bm_gpio_config(const bm_gpio_cfg_t *cfg)
{
    if ((cfg == 0) || ((uint32_t)cfg->port >= (uint32_t)BM_PORT_COUNT) || (cfg->pin > 15U) || (cfg->af > 15U) ||
        ((uint32_t)cfg->mode > 3U) || ((uint32_t)cfg->speed > 3U) || ((uint32_t)cfg->pull > 2U)) {
        return BM_ERR_BADARG;
    }
    bm_gpio_port_clock(cfg->port);

    bm_gpio_regs_t *g = BM_GPIO_REGS(cfg->port);
    const uint32_t pin = cfg->pin;
    const uint32_t two = pin * 2U;

    /* Output type, speed and pull first, and the output level, so that the
     * pin drives the right level from the moment MODER selects output. */
    BM_MOD(g->OTYPER, BM_BIT(pin), BM_FIELD(cfg->otype, pin));
    BM_MOD(g->OSPEEDR, BM_FIELD(3U, two), BM_FIELD(cfg->speed, two));
    BM_MOD(g->PUPDR, BM_FIELD(3U, two), BM_FIELD(cfg->pull, two));
    if (cfg->mode == BM_GPIO_MODE_AF) {
        const uint32_t idx = pin >> 3;
        const uint32_t shift = (pin & 7U) * 4U;
        BM_MOD(g->AFR[idx], BM_FIELD(0xFU, shift), BM_FIELD(cfg->af, shift));
    }
    if ((cfg->mode == BM_GPIO_MODE_OUT) || (cfg->mode == BM_GPIO_MODE_AF)) {
        BM_WR(g->BSRR, (cfg->initial != 0U) ? BM_BIT(pin) : BM_BIT(pin + 16U));
    }
    BM_MOD(g->MODER, BM_FIELD(3U, two), BM_FIELD(cfg->mode, two));
    return BM_OK;
}

void bm_gpio_toggle(bm_port_t port, uint8_t pin)
{
    bm_gpio_regs_t *g = BM_GPIO_REGS(port);
    const uint32_t odr = BM_RD(g->ODR);
    BM_WR(g->BSRR, ((odr & BM_BIT(pin)) != 0U) ? BM_BIT(pin + 16U) : BM_BIT(pin));
}

bool bm_gpio_read(bm_port_t port, uint8_t pin)
{
    return (BM_RD(BM_GPIO_REGS(port)->IDR) & BM_BIT(pin)) != 0U;
}

bool bm_gpio_read_output(bm_port_t port, uint8_t pin)
{
    return (BM_RD(BM_GPIO_REGS(port)->ODR) & BM_BIT(pin)) != 0U;
}

bm_err_t bm_gpio_lock(bm_port_t port, uint16_t mask)
{
    if ((uint32_t)port >= (uint32_t)BM_PORT_COUNT) {
        return BM_ERR_BADARG;
    }
    bm_gpio_regs_t *g = BM_GPIO_REGS(port);
    /* Lock key write sequence: LCKK=1 + mask, LCKK=0 + mask, LCKK=1 + mask,
     * then two reads; the second read returns LCKK=1 when the lock is active. */
    BM_WR(g->LCKR, BM_GPIO_LCKR_LCKK | mask);
    BM_WR(g->LCKR, (uint32_t)mask);
    BM_WR(g->LCKR, BM_GPIO_LCKR_LCKK | mask);
    (void)BM_RD(g->LCKR);
    if ((BM_RD(g->LCKR) & BM_GPIO_LCKR_LCKK) == 0U) {
        return BM_ERR_HW;
    }
    return BM_OK;
}

void bm_gpio_park_unused(bm_port_t port, uint16_t used_mask)
{
    uint16_t keep = used_mask;
    if (port == BM_PORT_A) {
        keep |= (uint16_t)(BM_BIT(13) | BM_BIT(14)); /* SWDIO, SWCLK */
    } else if (port == BM_PORT_B) {
        keep |= (uint16_t)BM_BIT(3); /* SWO */
    } else {
        /* no debug pins on other ports */
    }
    bm_gpio_port_clock(port);
    bm_gpio_regs_t *g = BM_GPIO_REGS(port);
    uint32_t moder = BM_RD(g->MODER);
    uint32_t pupdr = BM_RD(g->PUPDR);
    for (uint32_t pin = 0U; pin < 16U; pin++) {
        if ((keep & BM_BIT(pin)) == 0U) {
            moder |= BM_FIELD(3U, pin * 2U);
            pupdr &= ~BM_FIELD(3U, pin * 2U);
        }
    }
    BM_WR(g->PUPDR, pupdr);
    BM_WR(g->MODER, moder);
}
