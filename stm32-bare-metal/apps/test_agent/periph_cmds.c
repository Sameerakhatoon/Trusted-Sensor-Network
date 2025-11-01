/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Test-agent commands for the M4 to M7 peripherals: I2C, SPI, CAN, ADC, PWM,
 * input capture, low power, plus their TEST_RUN entries and STATS blocks.
 * Test builds only (ADR-012).
 */
#include <string.h>

#include "bm_acc.h"
#include "bm_adc.h"
#include "bm_app.h"
#include "bm_can.h"
#include "bm_cpu.h"
#include "bm_exti.h"
#include "bm_gpio.h"
#include "bm_i2c.h"
#include "bm_irq.h"
#include "bm_log.h"
#include "bm_mpu.h"
#include "bm_nvic.h"
#include "bm_pwr.h"
#include "bm_regs.h"
#include "bm_rtc.h"
#include "bm_spi.h"
#include "bm_sup.h"
#include "bm_sys.h"
#include "bm_tim.h"
#include "bm_time.h"
#include "bm_uart.h"
#include "bm_wdg.h"
#include "bme280.h"
#include "irq_prio.h"
#include "mb997.h"
#include "periph_cmds.h"

#if !BM_RELEASE

extern uint8_t g_bm_app_acc_type;
extern uint8_t g_bm_app_rtc_src;

static const acc_ops_t *s_acc;

/* CAN RX hook as an RTOS would register it (repo 3): count the calls and
 * keep the pending counts, reported by TEST_RUN can_rx_hook. */
static volatile uint32_t s_can_hook_calls;
static volatile uint32_t s_can_hook_last;
static volatile uint32_t s_can_hook_max;

static void can_rx_hook(uint8_t fifo, uint32_t pending, void *ctx)
{
    (void)fifo;
    (void)ctx;
    s_can_hook_calls++;
    s_can_hook_last = pending;
    if (pending > s_can_hook_max) {
        s_can_hook_max = pending;
    }
}
/* Motion wake threshold for LOWPOWER with the accelerometer source: a light
 * tap on the board (HIL-PWR-03 step 2). */
#define MOTION_WAKE_MG 250U
static bme280_t s_bme;
static bm_err_t s_bme_status = BM_ERR_STATE;
static volatile uint32_t s_acc_samples;
static int16_t s_acc_last[3];
static volatile uint32_t s_can_rx;
static int s_sup_main = -1;
static volatile bool s_block_checkin;

/* ---- BME280 over I2C1 ---- */

static bm_err_t bme_wr(void *ctx, uint8_t reg, uint8_t v)
{
    const uint8_t buf[2] = {reg, v};
    const bm_i2c_xfer_t x = {.addr7 = *(const uint8_t *)ctx, .wr = buf, .wr_len = 2U};
    return bm_i2c_xfer(&x);
}

static bm_err_t bme_rd(void *ctx, uint8_t reg, uint8_t *out, size_t n)
{
    const bm_i2c_xfer_t x = {.addr7 = *(const uint8_t *)ctx, .wr = &reg, .wr_len = 1U, .rd = out, .rd_len = n};
    return bm_i2c_xfer(&x);
}

static uint8_t s_bme_addr = BM_BME280_ADDR7;
static const bme280_bus_t s_bme_bus = {bme_wr, bme_rd, bm_delay_us, &s_bme_addr};

static void acc_cb(const int16_t mg[3], void *ctx)
{
    (void)ctx;
    s_acc_last[0] = mg[0];
    s_acc_last[1] = mg[1];
    s_acc_last[2] = mg[2];
    s_acc_samples++;
}

/* FIFO watermark mode (BM-ACC-07), reported by TEST_RUN acc_fifo. */
static volatile uint32_t s_fifo_calls;
static volatile uint32_t s_fifo_samples;
static volatile uint32_t s_fifo_ovrn;
static volatile uint8_t s_fifo_nmin;
static volatile uint8_t s_fifo_nmax;
static int16_t s_fifo_last[3];

static void acc_fifo_cb(const int16_t (*mg)[3], uint8_t n, uint8_t overrun, void *ctx)
{
    (void)ctx;
    s_fifo_calls++;
    s_fifo_samples += n;
    if (overrun != 0U) {
        s_fifo_ovrn++;
    }
    if (n < s_fifo_nmin) {
        s_fifo_nmin = n;
    }
    if (n > s_fifo_nmax) {
        s_fifo_nmax = n;
    }
    if (n > 0U) {
        s_fifo_last[0] = mg[n - 1U][0];
        s_fifo_last[1] = mg[n - 1U][1];
        s_fifo_last[2] = mg[n - 1U][2];
    }
}

/* init(odr) then the watermark FIFO (wtm 1 to 31) or data ready (wtm 0).
 * An enable meets the interrupt-driven burst on the bus now and then
 * (BM_ERR_BUSY); it is safe to repeat. */
static bm_err_t acc_set_mode(uint16_t odr_hz, uint8_t wtm)
{
    bm_err_t err = BM_ERR_BUSY;
    for (uint32_t i = 0U; (i < 5U) && (err == BM_ERR_BUSY); i++) {
        if (i != 0U) {
            bm_delay_us(500U);
        }
        err = s_acc->init(odr_hz, 2U);
        if (err == BM_OK) {
            err = (wtm != 0U) ? s_acc->enable_fifo(wtm, acc_fifo_cb, NULL) : s_acc->enable_drdy_irq(acc_cb, NULL);
        }
    }
    return err;
}

static void wait_ms(uint32_t ms)
{
    const uint32_t t0 = bm_time_ms();
    while (!bm_deadline_passed(t0, ms, bm_time_ms())) {
        /* interrupts deliver the samples */
    }
}

/* TEST_RUN acc_fifo: b[1] watermark, b[2..3] run ms, b[4..5] hold-off ms
 * (optional), b[6] Stop seconds (optional). 400 Hz with the FIFO watermark;
 * with a hold-off, EXTI0 is masked in the NVIC for that long first, so the
 * watermark is not serviced and the FIFO overruns. With Stop seconds, the
 * core then enters Stop with the CAN and RTC sources for that long: EXTI 0
 * is lent to CAN1 RX (PD0) and INT1 rises unseen while the FIFO fills
 * (BM_WAKE_CAN), then the run continues. Then data ready at 100 Hz again,
 * as at boot. Reply: callbacks (4), samples (4), smallest and largest n
 * (1, 1), callbacks with overrun (4), ms from the enable to the end (4),
 * INT1 stalls in the run (4), last sample X, Y, Z in mg (2 each); with Stop
 * seconds also samples after the wake (4) and ms after the wake (4). */
static bm_err_t acc_fifo_run(const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    if (s_acc == NULL) {
        return BM_ERR_STATE;
    }
    if (len < 4U) {
        return BM_ERR_BADARG;
    }
    const uint8_t wtm = b[1];
    const uint32_t run_ms = bm_get_le16(&b[2]);
    const uint32_t hold_ms = (len >= 6U) ? bm_get_le16(&b[4]) : 0U;
    const uint32_t stop_s = (len >= 7U) ? b[6] : 0U;
    uint32_t after_samples0 = 0U;
    uint32_t after_t0 = 0U;
    bm_acc_stats_t st0;
    bm_acc_get_stats(&st0);
    s_fifo_calls = 0U;
    s_fifo_samples = 0U;
    s_fifo_ovrn = 0U;
    s_fifo_nmin = 0xFFU;
    s_fifo_nmax = 0U;
    (void)memset(s_fifo_last, 0, sizeof s_fifo_last);
    bm_err_t err = (wtm == 0U) ? BM_ERR_BADARG : acc_set_mode(400U, wtm);
    const uint32_t t0 = bm_time_ms();
    if (err == BM_OK) {
        if (hold_ms != 0U) {
            bm_nvic_disable(BM_IRQ_EXTI0);
            wait_ms(hold_ms);
            err = bm_exti_irq_enable(0U, BM_PRIO_SENSOR);
        }
        if ((err == BM_OK) && (stop_s != 0U)) {
            bm_ignore(bm_uart_flush(50U));
            bm_ignore(bm_iwdg_wait_idle());
            bm_ignore(bm_rtc_wakeup_every(stop_s));
            const bm_pwr_stop_cfg_t c = {.low_power_regulator = true,
                                         .flash_power_down = false,
                                         .wake_mask = (uint32_t)BM_WAKE_RTC | (uint32_t)BM_WAKE_CAN};
            uint32_t by = 0U;
            for (uint32_t i = 0U; (i < 1000U) && (err == BM_OK) && (by == 0U); i++) {
                err = bm_pwr_stop(&c, &by);
            }
            bm_ignore(bm_rtc_resync());
            bm_ignore(bm_rtc_wakeup_stop());
            const uint32_t pa = bm_crit_enter();
            after_samples0 = s_fifo_samples;
            bm_crit_exit(pa);
            after_t0 = bm_time_ms();
        }
        wait_ms(run_ms);
    }
    const uint32_t prev = bm_crit_enter();
    const uint32_t calls = s_fifo_calls;
    const uint32_t samples = s_fifo_samples;
    const uint32_t ovrn = s_fifo_ovrn;
    const uint8_t nmin = s_fifo_nmin;
    const uint8_t nmax = s_fifo_nmax;
    const int16_t last[3] = {s_fifo_last[0], s_fifo_last[1], s_fifo_last[2]};
    bm_crit_exit(prev);
    const uint32_t elapsed = bm_time_ms() - t0;
    const bm_err_t rerr = acc_set_mode(100U, 0U);
    bm_acc_stats_t st1;
    bm_acc_get_stats(&st1);
    bm_put_le32(r, calls);
    bm_put_le32(&r[4], samples);
    r[8] = (calls != 0U) ? nmin : 0U;
    r[9] = nmax;
    bm_put_le32(&r[10], ovrn);
    bm_put_le32(&r[14], elapsed);
    bm_put_le32(&r[18], st1.drdy_stalls - st0.drdy_stalls);
    bm_put_le16(&r[22], (uint16_t)last[0]);
    bm_put_le16(&r[24], (uint16_t)last[1]);
    bm_put_le16(&r[26], (uint16_t)last[2]);
    *rl = 28U;
    if (stop_s != 0U) {
        bm_put_le32(&r[28], samples - after_samples0);
        bm_put_le32(&r[32], (t0 + elapsed) - after_t0);
        *rl = 36U;
    }
    return (err != BM_OK) ? err : rerr;
}

static void periph_tick(uint32_t now_ms)
{
    bm_i2c_tick(now_ms);
    bm_can_tick(now_ms);
    bm_acc_poll(now_ms);
}

void bm_periph_init(void)
{
    /* I2C1 and the BME280 (the CS43L22 stays in reset on PD4). */
    static const bm_i2c_board_t i2c_board = {BM_PORT_B, 6U, BM_PORT_B, 9U, 4U};
    bm_i2c_set_board(&i2c_board);
    if (bm_i2c_init(BM_I2C_FAST_400K) == BM_OK) {
        s_bme_status = bme280_init(&s_bme, &s_bme_bus, BM_BME280_ADDR7);
    }
    BM_LOG(BM_LOG_INFO, "bme280 init %d", (int32_t)s_bme_status);

    /* Accelerometer: probe by WHO_AM_I (BM-ACC-01). */
    uint8_t id = 0U;
    if (bm_acc_board_init() == BM_OK) {
        s_acc = bm_acc_probe(&id);
    }
    g_bm_app_acc_type = (uint8_t)bm_acc_type();
    if (s_acc != NULL) {
        bm_ignore(s_acc->init(100U, 2U));
        bm_ignore(s_acc->enable_drdy_irq(acc_cb, NULL));
        BM_LOG(BM_LOG_INFO, "accelerometer %s id %x", s_acc->name, (uint32_t)id);
    } else {
        BM_LOG(BM_LOG_WARN, "ACC_UNKNOWN id %x", (uint32_t)id);
    }

    /* CAN1: accept everything into FIFO 0, normal mode. Pins PD0/PD1. */
    bm_ignore(bm_gpio_config(bm_board_pin(BM_PIN_CAN1_RX)));
    bm_ignore(bm_gpio_config(bm_board_pin(BM_PIN_CAN1_TX)));
    static const bm_can_filter_t all[2] = {{0U, 0U, false, 0U}, {0U, 0U, true, 1U}};
    bm_can_set_rx_hook(can_rx_hook, NULL); /* before bm_can_init */
    const bm_err_t cerr = bm_can_init(500000U, BM_CAN_MODE_NORMAL, all, 2U);
    BM_LOG(BM_LOG_INFO, "can init %d", (int32_t)cerr);

    /* LSI calibration before the RTC prescaler and any IWDG start
     * (BM-WDG-02, BM-RTC-02). */
    uint32_t lsi_hz = 0U;
    const bm_err_t lerr = bm_sup_lsi_calibrate(&lsi_hz);
    BM_LOG(BM_LOG_INFO, "lsi %u Hz (%d)", lsi_hz, (int32_t)lerr);

    /* PVD on a falling supply (BM-RST-03). */
    const bm_err_t perr = bm_sup_pvd_enable();
    BM_LOG(BM_LOG_INFO, "pvd enable %d", (int32_t)perr);

    /* RTC and backup SRAM retention. */
    bm_rtc_src_t src = BM_RTC_SRC_NONE;
    bm_ignore(bm_bkpsram_init());
    if (bm_rtc_init(&src) == BM_OK) {
        g_bm_app_rtc_src = (uint8_t)src;
    }

    bm_ignore(bm_time_add_hook(periph_tick));
    s_sup_main = bm_sup_register("main");
}

const bme280_t *bm_periph_bme(void)
{
    return (s_bme_status == BM_OK) ? &s_bme : NULL;
}

void bm_periph_block_checkin(bool block)
{
    s_block_checkin = block;
}

void bm_periph_poll(void)
{
    static bool pvd_logged;
    if (bm_sup_pvd_seen() && !pvd_logged) {
        pvd_logged = true;
        BM_LOG(BM_LOG_WARN, "pvd: supply below threshold, flash inhibited");
    }
    if (!s_block_checkin) {
        bm_sup_checkin(s_sup_main);
    }
    (void)bm_sup_poll();
}

/* I2C_XFER: address, write count, read count, write bytes -> read bytes. */
static bm_err_t cmd_i2c(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    (void)p;
    (void)h;
    *rl = 0U;
    const size_t wn = b[1];
    const size_t rn = b[2];
    if (((3U + wn) > len) || (rn > 200U)) {
        return BM_ERR_BADARG;
    }
    const bm_i2c_xfer_t x = {.addr7 = b[0], .wr = &b[3], .wr_len = wn, .rd = r, .rd_len = rn};
    const bm_err_t err = bm_i2c_xfer(&x);
    *rl = (err == BM_OK) ? rn : 0U;
    return err;
}

/* SPI_XFER: bytes to the accelerometer chip select -> bytes received. */
static bm_err_t cmd_spi(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    (void)p;
    (void)h;
    static const bm_spi_dev_t dev = {BM_PORT_E, 3U, 1U, 1U, 16U, 0U, 0U};
    *rl = 0U;
    if ((len == 0U) || (len > BM_SPI_DMA_MAX)) {
        return BM_ERR_BADARG;
    }
    const bm_err_t err = bm_spi_xfer(&dev, b, r, len, NULL, NULL);
    *rl = (err == BM_OK) ? len : 0U;
    return err;
}

/* CAN_SEND: id (4), flags (1: bit0 ide, bit1 rtr), dlc, data. */
static bm_err_t cmd_can_send(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                             size_t *rl)
{
    (void)p;
    (void)h;
    (void)r;
    *rl = 0U;
    bm_can_frame_t f;
    (void)memset(&f, 0, sizeof f);
    f.id = bm_get_le32(b);
    f.ide = (b[4] & 1U) != 0U;
    f.rtr = (b[4] & 2U) != 0U;
    f.dlc = b[5];
    if ((f.dlc > 8U) || (len < (6U + f.dlc))) {
        return BM_ERR_BADARG;
    }
    (void)memcpy(f.data, &b[6], f.dlc);
    return bm_can_send(&f);
}

/* CAN_EVENT poll: up to 16 received frames: id (4), flags, dlc, fmi, data (8). */
static bm_err_t cmd_can_event(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                              size_t *rl)
{
    (void)p;
    (void)h;
    (void)b;
    (void)len;
    size_t o = 0U;
    bm_can_frame_t f;
    uint8_t fmi = 0U;
    while (((o + 15U) <= 240U) && bm_can_receive(&f, &fmi)) {
        bm_put_le32(&r[o], f.id);
        r[o + 4U] = (uint8_t)((f.ide ? 1U : 0U) | (f.rtr ? 2U : 0U));
        r[o + 5U] = f.dlc;
        r[o + 6U] = fmi;
        (void)memcpy(&r[o + 7U], f.data, 8U);
        o += 15U;
        s_can_rx++;
    }
    *rl = o;
    return BM_OK;
}

static volatile uint32_t s_ic_period;
static volatile uint32_t s_ic_high;

static void ic_cb(uint32_t period_us, uint32_t high_us, void *ctx)
{
    (void)ctx;
    s_ic_period = period_us;
    s_ic_high = high_us;
}

/* PWM_SET: channel, frequency (4), duty permille (2). */
static bm_err_t cmd_pwm(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    (void)p;
    (void)h;
    (void)len;
    (void)r;
    *rl = 0U;
    static const bm_pin_id_t leds[4] = {BM_PIN_LED_GREEN, BM_PIN_LED_ORANGE, BM_PIN_LED_RED, BM_PIN_LED_BLUE};
    if ((b[0] < 1U) || (b[0] > 4U)) {
        return BM_ERR_BADARG;
    }
    bm_ignore(bm_gpio_config(bm_board_pin(leds[b[0] - 1U])));
    bm_err_t err = bm_pwm_init(0x0FU);
    if (err == BM_OK) {
        err = bm_pwm_set(b[0], bm_get_le32(&b[1]), bm_get_le16(&b[5]));
    }
    return err;
}

/* IC_READ: start capture if needed; reply period and high time in us. */
static bm_err_t cmd_ic(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    (void)p;
    (void)h;
    (void)b;
    (void)len;
    static bool started;
    if (!started) {
        bm_ignore(bm_gpio_config(bm_board_pin(BM_PIN_TIM3_IC)));
        bm_ignore(bm_ic_init(ic_cb, NULL));
        started = true;
    }
    bm_put_le32(r, s_ic_period);
    bm_put_le32(&r[4], s_ic_high);
    *rl = 8U;
    return BM_OK;
}

/* ADC_READ: start the 100 Hz scan if needed; reply the last result. */
static bm_err_t cmd_adc(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    (void)p;
    (void)h;
    (void)b;
    (void)len;
    static bool started;
    *rl = 0U;
    if (!started) {
        bm_ignore(bm_gpio_config(bm_board_pin(BM_PIN_POT_ADC)));
        bm_err_t err = bm_adc_init(100U, NULL, NULL);
        if (err == BM_OK) {
            err = bm_adc_start();
        }
        if (err != BM_OK) {
            return err;
        }
        started = true;
    }
    bm_adc_result_t res;
    const bm_err_t err = bm_adc_last(&res);
    if (err != BM_OK) {
        return err;
    }
    bm_put_le32(r, res.seq);
    bm_put_le16(&r[4], (uint16_t)res.temp_c10);
    bm_put_le16(&r[6], res.vdda_mv);
    bm_put_le16(&r[8], res.ext_mv);
    bm_put_le16(&r[10], res.raw[0]);
    bm_put_le16(&r[12], res.raw[1]);
    bm_put_le16(&r[14], res.raw[2]);
    *rl = 16U;
    return BM_OK;
}

/* LOWPOWER: mode (1 sleep, 2 stop, 3 standby), wake mask, seconds. Stop
 * replies after the wake with the source; Standby resets. */
static bm_err_t cmd_lowpower(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                             size_t *rl)
{
    (void)p;
    (void)h;
    *rl = 0U;
    const uint32_t mask = b[1];
    const uint32_t secs = (len >= 3U) ? b[2] : 1U;
    if ((mask & (uint32_t)BM_WAKE_RTC) != 0U) {
        bm_ignore(bm_rtc_wakeup_every(secs));
    }
    if (((mask & (uint32_t)BM_WAKE_ACC) != 0U) && (s_acc != NULL)) {
        /* The sensor raises INT2 (PE1) on motion only once its detector is
         * programmed; bm_pwr_stop routes PE1 to EXTI 1 (BM-PWR-03). */
        const bm_err_t werr = s_acc->enable_motion_wake(MOTION_WAKE_MG);
        if (werr != BM_OK) {
            return werr;
        }
    }
    if (b[0] == 1U) {
        const uint32_t before = bm_time_ms();
        bm_pwr_sleep(false); /* the next interrupt (1 ms tick) wakes it */
        bm_put_le32(r, bm_time_ms() - before);
        *rl = 4U;
        return BM_OK;
    }
    if (b[0] == 2U) {
        bm_ignore(bm_uart_flush(50U));
        bm_ignore(bm_iwdg_wait_idle());
        const bm_pwr_stop_cfg_t c = {.low_power_regulator = true, .flash_power_down = false, .wake_mask = mask};
        uint32_t by = 0U;
        bm_err_t err = BM_OK;
        /* Other enabled interrupts (the accelerometer's data ready, the UART)
         * also end Stop, on silicon as here: go back to Stop until one of the
         * requested sources has woken the core, at most 1000 times. */
        for (uint32_t i = 0U; (i < 1000U) && (err == BM_OK) && (by == 0U); i++) {
            err = bm_pwr_stop(&c, &by);
        }
        bm_ignore(bm_rtc_resync());
        bm_ignore(bm_rtc_wakeup_stop());
        r[0] = (uint8_t)by;
        *rl = 1U;
        return err;
    }
    if (b[0] == 3U) {
        bm_ignore(bm_proto_send(&g_bm_proto, BM_PT_LOWPOWER, h->seq, BM_PROTO_FLAG_RESPONSE, "\0", 1U));
        bm_ignore(bm_uart_flush(50U));
        bm_pwr_standby(mask);
    }
    return BM_ERR_BADARG;
}

static bm_can_filter_t s_selftest_filters[4] = {
    {0x123U, 0x7FFU, false, 0U},         /* bank 0: standard 0x123 */
    {0x1ABCDE0U, 0x1FFFFFF0U, true, 1U}, /* bank 1: extended 0x1ABCDEx into FIFO 1 */
    {0x200U, 0x700U, false, 0U},         /* bank 2: standard 0x200 to 0x2FF */
    {0x0U, 0x0U, true, 1U},              /* bank 3: any other extended frame */
};

/* CAN silent loopback self-test (BM-CAN-10): frames through each bank must
 * come back with the right filter match index. */
static bm_err_t can_selftest(uint8_t *r, size_t *rl)
{
    static const struct {
        uint32_t id;
        bool ide;
        bool rtr;
        uint8_t fmi;
    } cases[] = {
        {0x123U, false, false, 0U},
        {0x1ABCDE5U, true, false, 0U},
        {0x2AAU, false, true, 1U},
        {0x0000777U, true, true, 1U},
    };
    bm_err_t err = bm_can_init(500000U, BM_CAN_MODE_SILENT_LOOPBACK, s_selftest_filters, 4U);
    uint32_t ok = 0U;
    for (uint32_t i = 0U; (i < (sizeof cases / sizeof cases[0])) && (err == BM_OK); i++) {
        bm_can_frame_t f;
        (void)memset(&f, 0, sizeof f);
        f.id = cases[i].id;
        f.ide = cases[i].ide;
        f.rtr = cases[i].rtr;
        f.dlc = cases[i].rtr ? 0U : 8U;
        for (uint8_t k = 0U; k < 8U; k++) {
            f.data[k] = (uint8_t)(i * 16U + k);
        }
        err = bm_can_send(&f);
        bm_can_frame_t got;
        uint8_t fmi = 0xFFU;
        bool have = false;
        for (uint32_t t = 0U; (t < 200U) && !have && (err == BM_OK); t++) {
            have = bm_can_receive(&got, &fmi);
            if (!have) {
                bm_delay_us(100U);
            }
        }
        if (have && (got.id == f.id) && (got.ide == f.ide) && (got.rtr == f.rtr) && (fmi == cases[i].fmi) &&
            (f.rtr || (memcmp(got.data, f.data, 8U) == 0))) {
            ok++;
        }
        r[1U + i] = fmi;
    }
    r[0] = (uint8_t)ok;
    *rl = 1U + (sizeof cases / sizeof cases[0]);
    static const bm_can_filter_t all[2] = {{0U, 0U, false, 0U}, {0U, 0U, true, 1U}};
    bm_ignore(bm_can_init(500000U, BM_CAN_MODE_NORMAL, all, 2U));
    if (err != BM_OK) {
        return err;
    }
    return (ok == (sizeof cases / sizeof cases[0])) ? BM_OK : BM_ERR_HW;
}

bm_err_t bm_periph_test_run(uint8_t id, const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    *rl = 0U;
    switch (id) {
    case BM_TR_CAN_SELFTEST:
        return can_selftest(r, rl);
    case BM_TR_I2C_PROBE: {
        /* Address in b[1]; a read of one byte, NACK expected for no device. */
        uint8_t v = 0U;
        const bm_i2c_xfer_t x = {.addr7 = (len > 1U) ? b[1] : 0x55U, .rd = &v, .rd_len = 1U};
        const bm_err_t err = bm_i2c_xfer(&x);
        r[0] = (uint8_t)(int8_t)err;
        *rl = 1U;
        return BM_OK;
    }
    case BM_TR_SPI_WHOAMI: {
        static const bm_spi_dev_t dev = {BM_PORT_E, 3U, 1U, 1U, 16U, 0U, 0U};
        const uint8_t tx[2] = {0x8FU, 0x00U};
        uint8_t rx[2] = {0U, 0U};
        const bm_err_t err = bm_spi_xfer(&dev, tx, rx, 2U, NULL, NULL);
        r[0] = rx[1];
        r[1] = (uint8_t)bm_acc_type();
        bm_put_le32(&r[2], BM_RD(BM_SPI1->CR1));
        *rl = 6U;
        return err;
    }
    case BM_TR_ACC_SAMPLE:
        bm_put_le32(r, s_acc_samples);
        bm_put_le16(&r[4], (uint16_t)s_acc_last[0]);
        bm_put_le16(&r[6], (uint16_t)s_acc_last[1]);
        bm_put_le16(&r[8], (uint16_t)s_acc_last[2]);
        *rl = 10U;
        return (s_acc != NULL) ? BM_OK : BM_ERR_STATE;
    case BM_TR_BME_MEASURE: {
        if (s_bme_status != BM_OK) {
            r[0] = (uint8_t)(int8_t)s_bme_status;
            *rl = 1U;
            return s_bme_status;
        }
        bme280_sample_t smp;
        const bm_err_t err = bme280_measure(&s_bme, &smp);
        bm_put_le32(r, (uint32_t)smp.temp_c100);
        bm_put_le32(&r[4], smp.press_q24_8);
        bm_put_le32(&r[8], smp.hum_q22_10);
        *rl = 12U;
        return err;
    }
    case BM_TR_RTC: {
        bm_rtc_time_t t;
        const bm_err_t err = bm_rtc_get(&t);
        r[0] = t.h;
        r[1] = t.m;
        r[2] = t.s;
        bm_put_le16(&r[3], t.year);
        r[5] = t.month;
        r[6] = t.day;
        r[7] = (uint8_t)bm_rtc_source();
        bm_put_le32(&r[8], bm_rtc_wakeup_count());
        *rl = 12U;
        return err;
    }
    case BM_TR_IWDG: {
        /* b[1..4] timeout ms; then stop checking in so the IWDG resets
         * (RN-WDG-01, FI-WDG-01). */
        const uint32_t ms = (len >= 5U) ? bm_get_le32(&b[1]) : 100U;
        const bm_err_t err = bm_iwdg_start(ms);
        bm_periph_block_checkin((len >= 6U) && (b[5] != 0U));
        return err;
    }
    case BM_TR_WWDG:
        /* Start the WWDG with the early wake-up; the main loop then hangs
         * through FAULT_INJECT hang (FI-WDG-02). */
        return bm_wwdg_start(0x7FU, true);
    case BM_TR_MPU_REGIONS_EXT:
        return BM_ERR_UNSUPPORTED;
    case BM_TR_CAN_SEND_MANY: {
        /* Send n frames with id b[1..4] and a counter payload, optionally
         * b[7..8] microseconds apart (Renode delivers a burst instantly,
         * faster than a real bus, so the RX FIFO of the far node fills). */
        const uint32_t n = (len >= 7U) ? bm_get_le16(&b[5]) : 100U;
        const uint32_t gap_us = (len >= 9U) ? bm_get_le16(&b[7]) : 0U;
        const uint32_t idv = (len >= 5U) ? bm_get_le32(&b[1]) : 0x180U;
        uint32_t sent = 0U;
        for (uint32_t i = 0U; i < n; i++) {
            bm_can_frame_t f;
            (void)memset(&f, 0, sizeof f);
            f.id = idv;
            f.dlc = 4U;
            bm_put_le32(f.data, i);
            const uint32_t t0 = bm_time_ms();
            while (bm_can_send(&f) == BM_ERR_NOSPACE) {
                if (bm_deadline_passed(t0, 200U, bm_time_ms())) {
                    break;
                }
            }
            sent++;
            if (gap_us != 0U) {
                bm_delay_us(gap_us);
            }
        }
        bm_put_le32(r, sent);
        *rl = 4U;
        return BM_OK;
    }
    case BM_TR_CAN_RX_HOOK:
        bm_put_le32(r, s_can_hook_calls);
        bm_put_le32(&r[4], s_can_hook_last);
        bm_put_le32(&r[8], s_can_hook_max);
        *rl = 12U;
        return BM_OK;
    case BM_TR_ACC_FIFO:
        return acc_fifo_run(b, len, r, rl);
    case BM_TR_LSI: {
        uint32_t hz = 0U;
        const bm_err_t err = bm_lsi_measure(&hz);
        bm_put_le32(r, hz);
        *rl = 4U;
        return err;
    }
    default:
        return BM_ERR_UNSUPPORTED;
    }
}

size_t bm_app_stats_extra(uint8_t *resp, size_t o, size_t cap)
{
    bm_i2c_stats_t i;
    bm_i2c_get_stats(&i);
    bm_can_stats_t c;
    bm_can_get_stats(&c);
    bm_spi_stats_t s;
    bm_spi_get_stats(&s);
    bm_acc_stats_t a;
    bm_acc_get_stats(&a);
    const uint32_t iv[] = {i.transfers,        i.nacks,      i.timeouts,   i.berr,     i.arlo,
                           i.swrst_recoveries, i.bus_clears, i.rcc_resets, i.give_ups, i.faulted};
    const uint32_t cv[] = {c.tx_frames,  c.rx_fifo[0], c.rx_fifo[1], c.tx_errors, c.arb_lost, c.fifo_overruns,
                           c.rx_dropped, c.to_bus_off, c.recoveries, c.tec,       c.rec,      c.state};
    const uint32_t sv[] = {s.transfers, s.dma_transfers, s.overruns,    s.mode_faults,
                           s.timeouts,  a.samples,       a.drdy_stalls, a.who_am_i};
    const struct {
        uint8_t id;
        const uint32_t *v;
        size_t n;
    } blocks[] = {{5U, iv, sizeof iv / 4U}, {6U, cv, sizeof cv / 4U}, {7U, sv, sizeof sv / 4U}};
    for (size_t k = 0U; k < (sizeof blocks / sizeof blocks[0]); k++) {
        if ((o + 2U + (blocks[k].n * 4U)) > cap) {
            break;
        }
        resp[o++] = blocks[k].id;
        resp[o++] = (uint8_t)(blocks[k].n * 4U);
        for (size_t j = 0U; j < blocks[k].n; j++) {
            bm_put_le32(&resp[o], blocks[k].v[j]);
            o += 4U;
        }
    }
    return o;
}

const bm_proto_cmd_t g_bm_periph_cmds[] = {
    {BM_PT_I2C_XFER, 3U, false, cmd_i2c},      {BM_PT_SPI_XFER, 1U, false, cmd_spi},
    {BM_PT_CAN_SEND, 6U, false, cmd_can_send}, {BM_PT_CAN_EVENT, 0U, false, cmd_can_event},
    {BM_PT_PWM_SET, 7U, false, cmd_pwm},       {BM_PT_IC_READ, 0U, false, cmd_ic},
    {BM_PT_ADC_READ, 0U, false, cmd_adc},      {BM_PT_LOWPOWER, 2U, false, cmd_lowpower},
};
const uint32_t g_bm_periph_cmd_count = sizeof g_bm_periph_cmds / sizeof g_bm_periph_cmds[0];

#endif
