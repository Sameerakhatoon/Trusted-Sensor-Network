/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_i2c.h"

#include <string.h>

#include "bm_clock.h"
#include "bm_cpu.h"
#include "bm_gpio.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"

typedef enum { ST_IDLE = 0, ST_START, ST_ADDR, ST_TX, ST_RX } state_t;

static bm_i2c_board_t s_board = {BM_PORT_B, 6U, BM_PORT_B, 9U, 4U};
static bm_i2c_speed_t s_speed = BM_I2C_FAST_400K;
static volatile state_t s_st;
static volatile bool s_busy;
static bm_i2c_xfer_t s_x;
static size_t s_wi;
static size_t s_ri;
static bool s_reading;
static bm_i2c_cb_t s_cb;
static void *s_ctx;
static volatile uint32_t s_ticks_left;
static uint32_t s_backoff_left;
static uint32_t s_backoff_attempt;
static bm_i2c_stats_t s_stats;
static void (*s_lock)(void);
static void (*s_unlock)(void);

bm_err_t bm_i2c_timing(uint32_t pclk1_mhz, bm_i2c_speed_t speed, uint32_t *ccr, uint32_t *trise)
{
    if ((pclk1_mhz < 2U) || (pclk1_mhz > 50U) || (ccr == NULL) || (trise == NULL)) {
        return BM_ERR_BADARG;
    }
    const uint32_t hz = pclk1_mhz * 1000000UL;
    if (speed == BM_I2C_FAST_400K) {
        /* DUTY = 0: Thigh = CCR x Tpclk, Tlow = 2 x CCR x Tpclk. */
        *ccr = hz / (3U * 400000UL);
        *trise = ((pclk1_mhz * 300U) / 1000U) + 1U;
    } else {
        /* Thigh = Tlow = CCR x Tpclk; rounding up keeps SCL at or below
         * 88 kHz (ES0182 2.10.4). */
        *ccr = (hz + (2U * 88000UL) - 1U) / (2U * 88000UL);
        *trise = pclk1_mhz + 1U;
    }
    return ((*ccr >= 4U) && (*ccr <= 0xFFFU)) ? BM_OK : BM_ERR_RANGE;
}

uint32_t bm_i2c_backoff_ms(uint32_t attempt)
{
    uint32_t ms = 100U;
    for (uint32_t i = 0U; (i < attempt) && (ms < 5000U); i++) {
        ms *= 2U;
    }
    return (ms > 5000U) ? 5000U : ms;
}

void bm_i2c_set_board(const bm_i2c_board_t *board)
{
    if (board != NULL) {
        s_board = *board;
    }
}

void bm_i2c_set_lock_hooks(void (*lock)(void), void (*unlock)(void))
{
    s_lock = lock;
    s_unlock = unlock;
}

bool bm_i2c_busy(void)
{
    return s_busy;
}

/* ---- pins ---- */

static void pin_mode(bm_port_t port, uint8_t pin, bm_gpio_mode_t mode, bool high)
{
    const bm_gpio_cfg_t c = {.port = port,
                             .pin = pin,
                             .mode = mode,
                             .otype = BM_GPIO_OPENDRAIN,
                             .speed = BM_GPIO_SPEED_MEDIUM,
                             .pull = BM_GPIO_PULL_NONE,
                             .af = s_board.af,
                             .initial = high ? 1U : 0U};
    bm_ignore(bm_gpio_config(&c));
}

static void hw_scl(bool high)
{
    bm_gpio_write(s_board.scl_port, s_board.scl_pin, high);
}

static void hw_sda(bool high)
{
    bm_gpio_write(s_board.sda_port, s_board.sda_pin, high);
}

static bool hw_scl_in(void)
{
    return bm_gpio_read(s_board.scl_port, s_board.scl_pin);
}

static bool hw_sda_in(void)
{
    return bm_gpio_read(s_board.sda_port, s_board.sda_pin);
}

static const bm_i2c_pins_t s_hw_pins = {hw_scl, hw_sda, hw_scl_in, hw_sda_in, bm_delay_us};

static void pins_to_gpio(void)
{
    pin_mode(s_board.scl_port, s_board.scl_pin, BM_GPIO_MODE_OUT, true);
    pin_mode(s_board.sda_port, s_board.sda_pin, BM_GPIO_MODE_OUT, true);
}

static void pins_to_af(void)
{
    /* Drive both high before the mode change: switching while SDA is low
     * and SCL high would create a false START (section 6.13 gotcha). */
    hw_scl(true);
    hw_sda(true);
    pin_mode(s_board.scl_port, s_board.scl_pin, BM_GPIO_MODE_AF, true);
    pin_mode(s_board.sda_port, s_board.sda_pin, BM_GPIO_MODE_AF, true);
}

bm_err_t bm_i2c_bus_clear(const bm_i2c_pins_t *p)
{
    if (p == NULL) {
        return BM_ERR_BADARG;
    }
    p->scl(true);
    p->sda(true);
    /* SCL held low by a crashed clock-stretching device: only a power
     * cycle helps, and pulsing would fight it (UM10204 bus clear). */
    for (uint32_t t = 0U; (t < 100U) && !p->scl_in(); t++) {
        p->delay_us(10U);
    }
    if (!p->scl_in()) {
        return BM_ERR_SCL_STUCK;
    }
    for (uint32_t i = 0U; (i < 9U) && !p->sda_in(); i++) {
        p->scl(false);
        p->delay_us(5U);
        p->scl(true);
        p->delay_us(5U);
    }
    /* STOP: SDA low while SCL is low, SCL high, then SDA rises. */
    p->scl(false);
    p->delay_us(5U);
    p->sda(false);
    p->delay_us(5U);
    p->scl(true);
    p->delay_us(5U);
    p->sda(true);
    p->delay_us(5U);
    return p->sda_in() ? BM_OK : BM_ERR_BUS;
}

/* ---- peripheral ---- */

static void regs_init(void)
{
    uint32_t ccr = 0U;
    uint32_t trise = 0U;
    const uint32_t mhz = bm_clock_hz(BM_CLK_PCLK1) / 1000000UL;
    bm_ignore(bm_i2c_timing(mhz, s_speed, &ccr, &trise));
    BM_WR(BM_I2C1->CR1, 0U);
    BM_WR(BM_I2C1->CR2, mhz & BM_I2C_CR2_FREQ_Msk);
    BM_WR(BM_I2C1->CCR, ccr | ((s_speed == BM_I2C_FAST_400K) ? BM_I2C_CCR_FS : 0U));
    BM_WR(BM_I2C1->TRISE, trise);
    BM_WR(BM_I2C1->CR1, BM_I2C_CR1_PE);
}

static bool bus_ok(void)
{
    return hw_scl_in() && hw_sda_in() && ((BM_RD(BM_I2C1->SR2) & BM_I2C_SR2_BUSY) == 0U);
}

static void finish(bm_err_t st)
{
    BM_CLR(BM_I2C1->CR2, BM_I2C_CR2_ITEVTEN | BM_I2C_CR2_ITERREN | BM_I2C_CR2_ITBUFEN);
    BM_CLR(BM_I2C1->CR1, BM_I2C_CR1_POS);
    s_st = ST_IDLE;
    bm_i2c_cb_t cb = s_cb;
    void *ctx = s_ctx;
    s_busy = false;
    if (cb != NULL) {
        cb(st, ctx);
    }
}

bm_err_t bm_i2c_recover(void)
{
    /* 1. Software reset: clears every register, so configure again. Also
     *    the ES0182 2.10.3 workaround for a misplaced STOP. */
    BM_WR(BM_I2C1->CR1, BM_I2C_CR1_SWRST);
    BM_WR(BM_I2C1->CR1, 0U);
    regs_init();
    s_stats.swrst_recoveries++;
    if (bus_ok()) {
        return BM_OK;
    }
    /* 2. Bus clear with the pins as open-drain GPIO. */
    BM_CLR(BM_I2C1->CR1, BM_I2C_CR1_PE);
    pins_to_gpio();
    const bm_err_t clr = bm_i2c_bus_clear(&s_hw_pins);
    pins_to_af();
    s_stats.bus_clears++;
    regs_init();
    if ((clr == BM_OK) && bus_ok()) {
        return BM_OK;
    }
    /* 3. RCC peripheral reset and full re-initialisation. */
    bm_rcc_reset(&BM_RCC->APB1RSTR, BM_RCC_APB1RSTR_I2C1RST);
    regs_init();
    s_stats.rcc_resets++;
    if (bus_ok()) {
        return BM_OK;
    }
    /* 4. Give up for now; bm_i2c_tick retries with back-off. */
    s_stats.give_ups++;
    s_stats.faulted = 1U;
    s_backoff_left = bm_i2c_backoff_ms(s_backoff_attempt);
    if (s_backoff_attempt < 16U) {
        s_backoff_attempt++;
    }
    return (clr == BM_ERR_SCL_STUCK) ? BM_ERR_SCL_STUCK : BM_ERR_BUS;
}

bm_err_t bm_i2c_init(bm_i2c_speed_t speed)
{
    s_speed = speed;
    s_st = ST_IDLE;
    s_busy = false;
    bm_rcc_enable(&BM_RCC->APB1ENR, BM_RCC_APB1ENR_I2C1EN);
    /* BM-I2C-10: a slave may hold SDA after an MCU reset mid-byte. Check
     * the lines as inputs before enabling the peripheral. */
    pin_mode(s_board.scl_port, s_board.scl_pin, BM_GPIO_MODE_IN, true);
    pin_mode(s_board.sda_port, s_board.sda_pin, BM_GPIO_MODE_IN, true);
    bm_err_t err = BM_OK;
    if (!hw_sda_in() || !hw_scl_in()) {
        pins_to_gpio();
        err = bm_i2c_bus_clear(&s_hw_pins);
        s_stats.bus_clears++;
    }
    pins_to_af();
    bm_rcc_reset(&BM_RCC->APB1RSTR, BM_RCC_APB1RSTR_I2C1RST);
    regs_init();
    if (err == BM_OK) {
        err = bm_nvic_enable_rtos(BM_IRQ_I2C1_EV, BM_PRIO_I2C1);
    }
    if (err == BM_OK) {
        err = bm_nvic_enable_rtos(BM_IRQ_I2C1_ER, BM_PRIO_I2C1);
    }
    return err;
}

bm_err_t bm_i2c_xfer_async(const bm_i2c_xfer_t *x, bm_i2c_cb_t cb, void *ctx)
{
    if ((x == NULL) || (x->addr7 > 0x7FU) || ((x->wr_len == 0U) && (x->rd_len == 0U)) || (x->wr_len > 255U) ||
        (x->rd_len > 255U) || ((x->wr_len > 0U) && (x->wr == NULL)) || ((x->rd_len > 0U) && (x->rd == NULL))) {
        return BM_ERR_BADARG;
    }
    const uint32_t prev = bm_crit_enter_all();
    if (s_busy) {
        bm_crit_exit_all(prev);
        s_stats.busy_rejects++;
        return BM_ERR_BUSY;
    }
    if (s_stats.faulted != 0U) {
        bm_crit_exit_all(prev);
        return BM_ERR_BUS;
    }
    s_busy = true;
    bm_crit_exit_all(prev);

    s_x = *x;
    s_wi = 0U;
    s_ri = 0U;
    s_reading = (x->wr_len == 0U);
    s_cb = cb;
    s_ctx = ctx;
    s_ticks_left =
        (x->timeout_ms != 0U) ? x->timeout_ms : (10U + (uint32_t)(((x->wr_len + x->rd_len) * 100U + 999U) / 1000U));
    s_stats.transfers++;
    s_st = ST_START;
    BM_SET(BM_I2C1->CR1, BM_I2C_CR1_ACK);
    BM_SET(BM_I2C1->CR2, BM_I2C_CR2_ITEVTEN | BM_I2C_CR2_ITERREN | BM_I2C_CR2_ITBUFEN);
    BM_SET(BM_I2C1->CR1, BM_I2C_CR1_START);
    return BM_OK;
}

static volatile bool s_blk_done;
static volatile bm_err_t s_blk_status;

static void blk_cb(bm_err_t st, void *ctx)
{
    (void)ctx;
    s_blk_status = st;
    s_blk_done = true;
}

bm_err_t bm_i2c_xfer(const bm_i2c_xfer_t *x)
{
    if (s_lock != NULL) {
        s_lock();
    }
    s_blk_done = false;
    bm_err_t err = bm_i2c_xfer_async(x, blk_cb, NULL);
    if (err == BM_OK) {
        /* The deadline in bm_i2c_tick ends a hung transfer; this bound is a
         * second line of defence if the time base is not running. */
        const uint32_t limit_us = ((x->timeout_ms != 0U) ? x->timeout_ms : 40U) * 1000U + 50000U;
        for (uint32_t t = 0U; (t < limit_us) && !s_blk_done; t += 10U) {
            bm_delay_us(10U);
        }
        if (!s_blk_done) {
            const uint32_t prev = bm_crit_enter_all();
            if (s_busy) {
                s_stats.timeouts++;
                finish(BM_ERR_TIMEOUT);
                bm_ignore(bm_i2c_recover());
            }
            bm_crit_exit_all(prev);
        }
        err = s_blk_done ? s_blk_status : BM_ERR_TIMEOUT;
    }
    if (s_unlock != NULL) {
        s_unlock();
    }
    return err;
}

void bm_i2c_ev_isr(void)
{
    bm_i2c_regs_t *r = BM_I2C1;
    const uint32_t sr1 = BM_RD(r->SR1);

    if ((sr1 & BM_I2C_SR1_SB) != 0U) {
        /* Writing DR after reading SR1 clears SB. */
        BM_WR(r->DR, ((uint32_t)s_x.addr7 << 1) | (s_reading ? 1U : 0U));
        BM_SET(r->CR2, BM_I2C_CR2_ITBUFEN);
        s_st = ST_ADDR;
        return;
    }
    if ((sr1 & BM_I2C_SR1_ADDR) != 0U) {
        if (!s_reading) {
            (void)BM_RD(r->SR2); /* SR1 then SR2 clears ADDR */
            s_st = ST_TX;
            return;
        }
        const size_t n = s_x.rd_len;
        if (n == 1U) {
            /* RM0090 1-byte reception: ACK = 0, clear ADDR, STOP = 1. */
            BM_CLR(r->CR1, BM_I2C_CR1_ACK);
            (void)BM_RD(r->SR2);
            BM_SET(r->CR1, BM_I2C_CR1_STOP);
        } else if (n == 2U) {
            /* 2-byte reception: POS = 1 and ACK = 0 before clearing ADDR,
             * then wait for BTF. */
            BM_SET(r->CR1, BM_I2C_CR1_POS);
            BM_CLR(r->CR1, BM_I2C_CR1_ACK);
            (void)BM_RD(r->SR2);
            BM_CLR(r->CR2, BM_I2C_CR2_ITBUFEN);
        } else {
            BM_SET(r->CR1, BM_I2C_CR1_ACK);
            (void)BM_RD(r->SR2);
            if (n == 3U) {
                BM_CLR(r->CR2, BM_I2C_CR2_ITBUFEN); /* go straight to BTF waits */
            }
        }
        s_st = ST_RX;
        return;
    }
    if (s_st == ST_TX) {
        if ((sr1 & BM_I2C_SR1_BTF) != 0U) {
            if (s_wi < s_x.wr_len) {
                BM_WR(r->DR, s_x.wr[s_wi++]);
                return;
            }
            if (s_x.rd_len > 0U) {
                s_reading = true; /* repeated START for the read phase */
                s_st = ST_START;
                BM_SET(r->CR1, BM_I2C_CR1_START);
            } else {
                BM_SET(r->CR1, BM_I2C_CR1_STOP);
                finish(BM_OK);
            }
            return;
        }
        if ((sr1 & BM_I2C_SR1_TXE) != 0U) {
            if (s_wi < s_x.wr_len) {
                BM_WR(r->DR, s_x.wr[s_wi++]);
            } else {
                BM_CLR(r->CR2, BM_I2C_CR2_ITBUFEN); /* wait for BTF only */
            }
        }
        return;
    }
    if (s_st == ST_RX) {
        const size_t n = s_x.rd_len;
        if (n == 1U) {
            if ((sr1 & BM_I2C_SR1_RXNE) != 0U) {
                s_x.rd[0] = (uint8_t)BM_RD(r->DR);
                finish(BM_OK);
            }
            return;
        }
        if (n == 2U) {
            if ((sr1 & BM_I2C_SR1_BTF) != 0U) {
                BM_SET(r->CR1, BM_I2C_CR1_STOP);
                s_x.rd[0] = (uint8_t)BM_RD(r->DR);
                s_x.rd[1] = (uint8_t)BM_RD(r->DR);
                finish(BM_OK);
            }
            return;
        }
        const size_t remaining = n - s_ri;
        if (remaining > 3U) {
            if ((sr1 & BM_I2C_SR1_RXNE) != 0U) {
                s_x.rd[s_ri++] = (uint8_t)BM_RD(r->DR);
                if ((n - s_ri) == 3U) {
                    BM_CLR(r->CR2, BM_I2C_CR2_ITBUFEN);
                }
            }
        } else if (remaining == 3U) {
            /* Data N-2 in DR, N-1 in the shift register: NACK the last. */
            if ((sr1 & BM_I2C_SR1_BTF) != 0U) {
                BM_CLR(r->CR1, BM_I2C_CR1_ACK);
                s_x.rd[s_ri++] = (uint8_t)BM_RD(r->DR);
            }
        } else {
            if ((sr1 & BM_I2C_SR1_BTF) != 0U) {
                BM_SET(r->CR1, BM_I2C_CR1_STOP);
                s_x.rd[s_ri++] = (uint8_t)BM_RD(r->DR);
                s_x.rd[s_ri++] = (uint8_t)BM_RD(r->DR);
                finish(BM_OK);
            }
        }
    }
}

void bm_i2c_er_isr(void)
{
    bm_i2c_regs_t *r = BM_I2C1;
    const uint32_t sr1 = BM_RD(r->SR1);
    /* Error flags are rc_w0: write 0 to the bit, 1 elsewhere. */
    if ((sr1 & BM_I2C_SR1_BERR) != 0U) {
        BM_WR(r->SR1, ~BM_I2C_SR1_BERR & 0xFFFFUL);
        s_stats.berr++; /* ES0182 2.10.1: spurious in master mode; continue */
    }
    if ((sr1 & BM_I2C_SR1_OVR) != 0U) {
        BM_WR(r->SR1, ~BM_I2C_SR1_OVR & 0xFFFFUL);
        s_stats.ovr++;
    }
    if ((sr1 & BM_I2C_SR1_ARLO) != 0U) {
        BM_WR(r->SR1, ~BM_I2C_SR1_ARLO & 0xFFFFUL);
        s_stats.arlo++;
        if (s_busy) {
            finish(BM_ERR_ARLO); /* the master already released the bus */
        }
        return;
    }
    if ((sr1 & BM_I2C_SR1_AF) != 0U) {
        BM_WR(r->SR1, ~BM_I2C_SR1_AF & 0xFFFFUL);
        BM_SET(r->CR1, BM_I2C_CR1_STOP);
        s_stats.nacks++;
        if (s_st == ST_TX) {
            /* Data NACK: report how many bytes the slave accepted. */
            s_stats.data_nack_accepted = (s_wi > 0U) ? (uint32_t)(s_wi - 1U) : 0U;
        }
        if (s_busy) {
            finish(BM_ERR_NACK); /* address NACK: no recovery (BM-I2C-05) */
        }
    }
}

void bm_i2c_tick(uint32_t now_ms)
{
    (void)now_ms;
    if (s_busy) {
        if (s_ticks_left > 0U) {
            s_ticks_left--;
        }
        if (s_ticks_left == 0U) {
            const uint32_t prev = bm_crit_enter_all();
            if (s_busy) {
                s_stats.timeouts++;
                finish(BM_ERR_TIMEOUT);
                bm_ignore(bm_i2c_recover());
            }
            bm_crit_exit_all(prev);
        }
        return;
    }
    if ((s_stats.faulted != 0U) && (s_backoff_left > 0U)) {
        s_backoff_left--;
        if (s_backoff_left == 0U) {
            s_stats.faulted = 0U;
            if (bm_i2c_recover() == BM_OK) {
                s_backoff_attempt = 0U;
            }
        }
    }
}

void bm_i2c_get_stats(bm_i2c_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}

void I2C1_EV_IRQHandler(void);
void I2C1_ER_IRQHandler(void);

void I2C1_EV_IRQHandler(void)
{
    bm_i2c_ev_isr();
    bm_dsb();
}

void I2C1_ER_IRQHandler(void)
{
    bm_i2c_er_isr();
    bm_dsb();
}
