/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Bench TEST_RUN commands for the HIL suite (tests/hil/README.md; ids and a
 * one-line summary of each in bench_cmds.h). Test builds only (ADR-012):
 * test_cmds.c hands every id that bm_bench_serves() accepts to
 * bm_bench_test_run().
 *
 * Every command takes a fixed number of argument bytes after the id and
 * replies with a fixed number of bytes (bkpsram_pattern: only op 2 has a
 * reply); any other argument length is BM_ERR_BADARG with an empty reply.
 * All integers are little-endian. Work that must follow the reply (a baud
 * rate change, the BME280 stream, the time-base pulses) runs from
 * bm_bench_poll() or the 1 ms time hook.
 *
 * Trace pins: TP0 PE7, TP1 PE8, TP2 PE9, TP3 PE10 (bsp/board/mb997.c).
 */
#include "bench_cmds.h"

#include <string.h>

#include "bm_app.h"
#include "bm_bkp_map.h"
#include "bm_can.h"
#include "bm_clock.h"
#include "bm_core_regs.h"
#include "bm_cpu.h"
#include "bm_crash.h"
#include "bm_crc.h"
#include "bm_dma.h"
#include "bm_exti.h"
#include "bm_flash.h"
#include "bm_gpio.h"
#include "bm_i2c.h"
#include "bm_irq.h"
#include "bm_log.h"
#include "bm_nvic.h"
#include "bm_proto.h"
#include "bm_pwr.h"
#include "bm_regs.h"
#include "bm_rtc.h"
#include "bm_sup.h"
#include "bm_sys.h"
#include "bm_tim.h"
#include "bm_time.h"
#include "bm_uart.h"
#include "bm_wdg.h"
#include "bme280.h"
#include "mb997.h"
#include "periph_cmds.h"
#include "test_cmds.h"

#if !BM_RELEASE

extern uint8_t g_bm_app_rtc_src;

/* The backup SRAM test area must not overlap the crash record. */
_Static_assert((BM_BKPSRAM_CRASH_OFF + sizeof(bm_crash_record_v1)) <= BM_BKPSRAM_TEST_OFF,
               "bench test area after the crash record");
_Static_assert((BM_BKPSRAM_TEST_OFF + BM_BKPSRAM_TEST_LEN) <= (BM_BKPSRAM_CRASH_OFF + BM_BKPSRAM_CRASH_LEN),
               "bench test area inside the repo 1 crash area");

/* BKP9R: a marker in the top byte so a value left by other firmware is not
 * read as flags. */
#define BENCH_FLAGS_MARK 0xBE000000UL
#define BENCH_FLAGS_MASK 0xFF000000UL
#define BENCH_BOOT_TRACE BM_BIT(0)

#define LOOP_HZ_MAX       100000UL     /* exti_loop_count input frequency limit */
#define LATENCY_HZ        10000UL      /* irq_latency event rate */
#define SECTION_US        20U          /* irq_latency critical section length */
#define TOGGLE_ISR_HZ     100000UL     /* gpio_toggle_stress ISR toggle rate */
#define CRC_ISR_HZ        100000UL     /* crc_busy ISR attempt rate */
#define FPU_HZ            10000UL      /* fpu_latency event rate */
#define FPU_EVENTS        1000U        /* fpu_latency events per case */
#define HOLD_MAX_S        3600UL       /* longest run, sleep or stop hold */
#define DMA64_WORDS       16384U       /* 64 KB */
#define DMA64_CHUNK       1024U        /* words per DMA transfer (4 KB buffer) */
#define RESERVED_AHB1     0x40025000UL /* reserved, between BKPSRAM and DMA1 (RM0090 memory map) */
#define CRC_CHECK_VALUE   0x0376E6E7UL /* CRC-32/MPEG-2 of "123456789" */
#define IWDG_TRACE_PULSES 5U
#define BME_SAMPLES       100U

typedef bm_err_t (*bench_fn_t)(const uint8_t *a, uint8_t *r, size_t *rl);

typedef struct {
    uint8_t id;
    uint8_t args;  /* argument bytes after the id */
    uint8_t reply; /* reply bytes after the status */
    bench_fn_t fn;
} bench_cmd_t;

typedef struct {
    uint32_t w[DMA64_WORDS];
} flash64_t;

typedef struct {
    uint32_t w[BM_BKPSRAM_TEST_LEN / 4U];
} bkp_test_t;

static const bm_pin_id_t s_tp[4] = {BM_PIN_TP0, BM_PIN_TP1, BM_PIN_TP2, BM_PIN_TP3};
static const bm_pin_id_t s_leds[4] = {BM_PIN_LED_GREEN, BM_PIN_LED_ORANGE, BM_PIN_LED_RED, BM_PIN_LED_BLUE};
static const bm_can_filter_t s_can_all[2] = {{0U, 0U, false, 0U}, {0U, 0U, true, 1U}};

static uint32_t s_dma_buf[DMA64_CHUNK] __attribute__((section(".dma_bss"), aligned(4)));

static volatile uint32_t s_pending_baud;
static volatile bool s_bme_stream;

/* ---- helpers ---- */

static bm_err_t badarg(size_t *rl)
{
    *rl = 0U;
    return BM_ERR_BADARG;
}

static bm_err_t tp_config(uint32_t n)
{
    return bm_gpio_config(bm_board_pin(s_tp[n & 3U]));
}

static void tp_write(uint32_t n, bool level)
{
    const bm_gpio_cfg_t *c = bm_board_pin(s_tp[n & 3U]);
    bm_gpio_write(c->port, c->pin, level);
}

static bool tp_output(uint32_t n)
{
    const bm_gpio_cfg_t *c = bm_board_pin(s_tp[n & 3U]);
    return bm_gpio_read_output(c->port, c->pin);
}

/* True once ms have passed since t0 on the time base. */
static bool waited(uint32_t t0, uint32_t ms)
{
    return bm_deadline_passed(t0, ms, bm_time_ms());
}

/* One 32-bit word through the CRC unit's algorithm (CRC-32/MPEG-2, word
 * fed most significant bit first), in software. */
static uint32_t crc_mpeg2_word(uint32_t crc, uint32_t w)
{
    uint32_t c = crc ^ w;
    for (uint32_t b = 0U; b < 32U; b++) {
        c = ((c & 0x80000000UL) != 0U) ? ((c << 1) ^ 0x04C11DB7UL) : (c << 1);
    }
    return c;
}

static bm_err_t bme_burst(uint8_t addr7, uint8_t out[8])
{
    const uint8_t reg = BME280_REG_DATA;
    const bm_i2c_xfer_t x = {.addr7 = addr7, .wr = &reg, .wr_len = 1U, .rd = out, .rd_len = 8U};
    return bm_i2c_xfer(&x);
}

/* Enter Stop until one of want woke the core: other enabled interrupts (the
 * accelerometer's data ready, the UART) end Stop too, so go back, at most
 * 1000 times. PVU and RVU are waited for first (BM-WDG-03). */
static bm_err_t stop_until(bool lpds, bool fpds, uint32_t want, uint32_t *by)
{
    const bm_pwr_stop_cfg_t c = {.low_power_regulator = lpds, .flash_power_down = fpds, .wake_mask = want};
    bm_ignore(bm_uart_flush(50U));
    bm_err_t err = bm_iwdg_wait_idle();
    uint32_t got = 0U;
    for (uint32_t i = 0U; (i < 1000U) && (err == BM_OK) && ((got & want) == 0U); i++) {
        err = bm_pwr_stop(&c, &got);
    }
    *by = got;
    return err;
}

/* ---- boot, clock, GPIO ---- */

void bm_bench_boot_trace(void)
{
    const uint32_t v = bm_bkp_read(BM_BKP_REG_BENCH);
    if (((v & BENCH_FLAGS_MASK) == BENCH_FLAGS_MARK) && ((v & BENCH_BOOT_TRACE) != 0U)) {
        bm_gpio_cfg_t c = *bm_board_pin(BM_PIN_TP0);
        c.initial = 1U; /* BSRR before MODER: the pin goes straight high */
        bm_ignore(bm_gpio_config(&c));
    }
}

static bm_err_t run_boot_trace(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    if (a[0] > 1U) {
        return badarg(rl);
    }
    uint32_t v = bm_bkp_read(BM_BKP_REG_BENCH);
    v = ((v & BENCH_FLAGS_MASK) == BENCH_FLAGS_MARK) ? v : BENCH_FLAGS_MARK;
    v = (a[0] != 0U) ? (v | BENCH_BOOT_TRACE) : (v & ~BENCH_BOOT_TRACE);
    bm_bkp_write(BM_BKP_REG_BENCH, v);
    return BM_OK;
}

static bm_err_t run_mco1(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    if (a[0] > 1U) {
        return badarg(rl);
    }
    if (a[0] != 0U) {
        const bm_err_t err = bm_gpio_config(bm_board_pin(BM_PIN_MCO1));
        if (err != BM_OK) {
            return err;
        }
    }
    bm_clock_mco1_hse_div5(a[0] != 0U);
    return BM_OK;
}

static volatile uint32_t s_tog_isr;
static volatile uint32_t s_tog_isr_bad;
static volatile bool s_tog_level;

/* TP1 from the timer interrupt, through BSRR, with a read-back of ODR. */
static void toggle_isr(void *ctx)
{
    (void)ctx;
    const bool lv = !s_tog_level;
    s_tog_level = lv;
    tp_write(1U, lv);
    if (tp_output(1U) != lv) {
        s_tog_isr_bad++;
    }
    s_tog_isr++;
}

static bm_err_t run_gpio_toggle_stress(const uint8_t *a, uint8_t *r, size_t *rl)
{
    const uint32_t n = bm_get_le32(a);
    if ((n == 0U) || (n > 10000000UL)) {
        return badarg(rl);
    }
    s_tog_isr = 0U;
    s_tog_isr_bad = 0U;
    s_tog_level = false;
    bm_err_t err = tp_config(0U);
    if (err == BM_OK) {
        err = tp_config(1U);
    }
    if (err == BM_OK) {
        err = bm_tim_periodic_start(TOGGLE_ISR_HZ, toggle_isr, NULL);
    }
    /* Each level lasts at least 0.5 us, so a 24 MS/s capture sees every
     * pulse as 12 samples and a glitch would stand out. */
    const uint32_t gap = g_bm_hclk_hz / 2000000UL;
    uint32_t done = 0U;
    uint32_t bad = 0U;
    bool level = false;
    uint32_t last = bm_dwt_cycles();
    while ((err == BM_OK) && (done < n)) {
        while ((bm_dwt_cycles() - last) < gap) {
            /* pace the toggles */
        }
        last = bm_dwt_cycles();
        level = !level;
        tp_write(0U, level);
        if (tp_output(0U) != level) {
            bad++;
        }
        done++;
    }
    bm_tim_periodic_stop();
    bm_put_le32(r, done);
    bm_put_le32(&r[4], s_tog_isr);
    bm_put_le32(&r[8], bad + s_tog_isr_bad);
    return err;
}

static bm_err_t run_gpio_lock_probe(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    const bm_gpio_cfg_t *c = bm_board_pin(BM_PIN_TP3);
    bm_gpio_regs_t *g = BM_GPIO_REGS(c->port);
    const uint32_t before = BM_RD(g->MODER);
    BM_WR(g->MODER, before ^ BM_FIELD(1U, (uint32_t)c->pin * 2U)); /* output <-> input */
    const uint32_t after = BM_RD(g->MODER);
    if (after != before) {
        BM_WR(g->MODER, before); /* not locked: put the pin back */
    }
    bm_put_le32(r, before);
    bm_put_le32(&r[4], after);
    return BM_OK;
}

static bm_err_t run_gpio_reconfig_leds(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    const uint32_t n = bm_get_le32(a);
    if ((n == 0U) || (n > 100000UL)) {
        return badarg(rl);
    }
    bm_err_t err = BM_OK;
    for (uint32_t cyc = 0U; (cyc < n) && (err == BM_OK); cyc++) {
        for (uint32_t k = 0U; (k < 4U) && (err == BM_OK); k++) {
            bm_gpio_cfg_t c = *bm_board_pin(s_leds[k]);
            c.mode = BM_GPIO_MODE_IN;
            err = bm_gpio_config(&c);
        }
        bm_delay_us(100U);
        /* PD12 and PD14 high, PD13 and PD15 low; swapped every other cycle. */
        for (uint32_t k = 0U; (k < 4U) && (err == BM_OK); k++) {
            bm_gpio_cfg_t c = *bm_board_pin(s_leds[k]);
            c.mode = BM_GPIO_MODE_OUT;
            c.otype = BM_GPIO_PUSHPULL;
            c.initial = ((k & 1U) == (cyc & 1U)) ? 1U : 0U;
            err = bm_gpio_config(&c);
        }
        bm_delay_us(100U);
    }
    for (uint32_t k = 0U; k < 4U; k++) {
        const bm_err_t e = bm_gpio_config(bm_board_pin(s_leds[k])); /* back to TIM4 */
        if (err == BM_OK) {
            err = e;
        }
    }
    return err;
}

/* ---- EXTI loopback: TIM4 CH1 (PD12) to PB4 on EXTI 4 ---- */

static volatile bool s_loop_latency;
static volatile uint32_t s_loop_cb;
static volatile uint32_t s_loop_pr;
static volatile uint32_t s_lat_target;
static volatile uint32_t s_lat_n;
static volatile uint32_t s_lat_min;
static volatile uint32_t s_lat_max;

static void loop_exti_cb(uint8_t line, void *ctx)
{
    (void)ctx;
    if (s_loop_latency) {
        tp_write(0U, true);
        const uint32_t c = bm_pwm_period_cycles();
        if (s_lat_n < s_lat_target) {
            if (c < s_lat_min) {
                s_lat_min = c;
            }
            if (c > s_lat_max) {
                s_lat_max = c;
            }
            s_lat_n++;
        }
    }
    /* The dispatcher cleared PR before this call (BM-IRQ-06). */
    if (bm_exti_pending(line)) {
        s_loop_pr++;
    }
    s_loop_cb++;
    if (s_loop_latency) {
        tp_write(0U, false);
    }
}

static bm_err_t loop_start(uint32_t hz, bool latency)
{
    s_loop_latency = latency;
    s_loop_cb = 0U;
    s_loop_pr = 0U;
    s_lat_n = 0U;
    s_lat_min = UINT32_MAX;
    s_lat_max = 0U;
    /* PB4 stays in its TIM3 alternate function: the input path to EXTI is
     * active in every mode but analog. */
    bm_err_t err = bm_gpio_config(bm_board_pin(BM_PIN_LED_GREEN));
    if (err == BM_OK) {
        err = bm_gpio_config(bm_board_pin(BM_PIN_TIM3_IC));
    }
    if ((err == BM_OK) && latency) {
        err = tp_config(0U);
    }
    if (err == BM_OK) {
        err = bm_pwm_init(0x0FU);
    }
    if (err == BM_OK) {
        err = bm_pwm_set(1U, hz, 500U);
    }
    bm_exti_release(4U); /* PE4, the software test line */
    if (err == BM_OK) {
        err = bm_exti_config(4U, BM_PORT_B, BM_EXTI_RISING, loop_exti_cb, NULL);
    }
    if (err == BM_OK) {
        err = bm_exti_irq_enable(4U, BM_PRIO_TEST);
    }
    return err;
}

static bm_err_t loop_stop(void)
{
    bm_exti_release(4U);
    return bm_test_agent_exti_restore();
}

static bm_err_t run_exti_loop_count(const uint8_t *a, uint8_t *r, size_t *rl)
{
    const uint32_t hz = bm_get_le32(a);
    const uint32_t ms = bm_get_le32(&a[4]);
    if ((hz == 0U) || (hz > LOOP_HZ_MAX) || (ms == 0U) || (ms > 60000UL)) {
        return badarg(rl);
    }
    bm_err_t err = loop_start(hz, false);
    if (err == BM_OK) {
        err = bm_pwm_count_periods(true);
    }
    uint32_t prim = bm_crit_enter_all();
    const uint32_t cb0 = s_loop_cb;
    const uint32_t pr0 = s_loop_pr;
    const uint32_t p0 = bm_pwm_periods();
    bm_crit_exit_all(prim);
    const uint32_t t0 = bm_time_ms();
    while ((err == BM_OK) && !waited(t0, ms)) {
        bm_wfi();
    }
    prim = bm_crit_enter_all();
    const uint32_t cb1 = s_loop_cb;
    const uint32_t pr1 = s_loop_pr;
    const uint32_t p1 = bm_pwm_periods();
    bm_crit_exit_all(prim);
    bm_ignore(bm_pwm_count_periods(false));
    const bm_err_t serr = loop_stop();
    bm_put_le32(r, cb1 - cb0);
    bm_put_le32(&r[4], p1 - p0);
    bm_put_le32(&r[8], pr1 - pr0);
    return (err != BM_OK) ? err : serr;
}

/* Latency in core cycles from the PD12 rising edge (the TIM4 update) to the
 * EXTI 4 callback, from the TIM4 counter read in the callback. Main runs
 * fixed 20 us sections: plain (mode 0), under BASEPRI level 5, which masks
 * the EXTI at BM_PRIO_TEST (mode 1), or under PRIMASK (mode 2). */
static bm_err_t run_irq_latency(const uint8_t *a, uint8_t *r, size_t *rl)
{
    const uint32_t n = bm_get_le32(a);
    const uint8_t mode = a[4];
    if ((n == 0U) || (n > 1000000UL) || (mode > 2U)) {
        return badarg(rl);
    }
    s_lat_target = n;
    bm_err_t err = loop_start(LATENCY_HZ, true);
    const uint32_t limit_ms = (n / (LATENCY_HZ / 1000UL)) + 1000UL;
    const uint32_t t0 = bm_time_ms();
    while ((err == BM_OK) && (s_lat_n < n) && !waited(t0, limit_ms)) {
        if (mode == 1U) {
            const uint32_t prev = bm_crit_enter();
            bm_delay_us(SECTION_US);
            bm_crit_exit(prev);
        } else if (mode == 2U) {
            const uint32_t prev = bm_crit_enter_all();
            bm_delay_us(SECTION_US);
            bm_crit_exit_all(prev);
        } else {
            bm_delay_us(SECTION_US);
        }
    }
    const uint32_t got = s_lat_n;
    const bm_err_t serr = loop_stop();
    bm_put_le32(r, (got > 0U) ? s_lat_min : 0U);
    bm_put_le32(&r[4], s_lat_max);
    if (err != BM_OK) {
        return err;
    }
    return (got < n) ? BM_ERR_TIMEOUT : serr;
}

/* ---- time base ---- */

static volatile uint32_t s_tp_left;
static volatile uint32_t s_tp_period;
static volatile uint32_t s_tp_next;
static volatile bool s_tp_high;

/* 1 ms hook (SysTick interrupt, or bm_time_poll with the TIM2 base). */
static void bench_tick(uint32_t now_ms)
{
    if (s_tp_high) {
        tp_write(1U, false);
        s_tp_high = false;
    }
    if ((s_tp_left != 0U) && ((now_ms - s_tp_next) < 0x80000000UL)) {
        tp_write(1U, true);
        s_tp_high = true;
        s_tp_next += s_tp_period;
        s_tp_left--;
    }
}

static bm_err_t run_time_pulse(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    const uint32_t period = bm_get_le32(a);
    const uint32_t pulses = bm_get_le32(&a[4]);
    if ((period == 0U) || (period > 3600000UL) || (pulses == 0U)) {
        return badarg(rl);
    }
    const bm_err_t err = tp_config(1U);
    if (err != BM_OK) {
        return err;
    }
    /* Rising edges at whole multiples of the period on the time base. */
    const uint32_t prim = bm_crit_enter_all();
    const uint32_t now = bm_time_ms();
    s_tp_period = period;
    s_tp_next = (now - (now % period)) + period;
    s_tp_left = pulses;
    bm_crit_exit_all(prim);
    return BM_OK;
}

static bm_err_t run_delay_pulse(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    const uint32_t us = bm_get_le32(a);
    const uint32_t reps = bm_get_le32(&a[4]);
    if ((us > 100000UL) || (reps == 0U) || (reps > 10000UL)) {
        return badarg(rl);
    }
    const bm_err_t err = tp_config(1U);
    if (err != BM_OK) {
        return err;
    }
    const uint32_t low_us = (us < 10U) ? 10U : us;
    for (uint32_t i = 0U; i < reps; i++) {
        tp_write(1U, true);
        bm_delay_us(us);
        tp_write(1U, false);
        bm_delay_us(low_us);
    }
    return BM_OK;
}

/* ---- DMA ---- */

static volatile uint32_t s_dma_done;
static volatile uint32_t s_dma_err;

static void bench_dma_cb(bm_dma_event_t ev, void *ctx)
{
    (void)ctx;
    if (ev == BM_DMA_EV_DONE) {
        s_dma_done++;
    } else if (ev == BM_DMA_EV_ERROR) {
        s_dma_err++;
    } else {
        /* half transfer: not enabled */
    }
}

static const bm_dma_cfg_t s_m2m = {.ctrl = 2U,
                                   .stream = 1U,
                                   .channel = 0U,
                                   .dir = BM_DMA_M2M,
                                   .circular = false,
                                   .minc = true,
                                   .pinc = true,
                                   .psize = 4U,
                                   .msize = 4U,
                                   .priority = 1U,
                                   .half_irq = false};

/* Wait for the next DMA2 stream 1 event after (d0, e0), bounded. */
static void dma_wait(uint32_t d0, uint32_t e0)
{
    const uint32_t t0 = bm_time_ms();
    while ((s_dma_done == d0) && (s_dma_err == e0) && !waited(t0, 100U)) {
        (void)bm_dma_busy(2U, 1U);
    }
}

/* 64 KB from the start of flash to SRAM1 in 4 KB transfers. While each
 * transfer runs the CPU computes the CRC unit's algorithm over the same
 * source words in software, counting the words it finished before the
 * transfer completed; the CRC unit then checks each copied chunk. */
static bm_err_t run_dma_m2m_64k(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    const flash64_t *src = BM_PERIPH(flash64_t, BM_FLASH_BASE_ADDR);
    uint32_t sw = 0xFFFFFFFFUL;
    uint32_t hw = 0U;
    uint32_t iters = 0U;
    bool intact = true;
    bm_err_t err = bm_dma_irq_enable(2U, 1U, BM_PRIO_TEST);
    for (uint32_t k = 0U; (k < (DMA64_WORDS / DMA64_CHUNK)) && (err == BM_OK); k++) {
        const uint32_t *s = &src->w[k * DMA64_CHUNK];
        const uint32_t d0 = s_dma_done;
        const uint32_t e0 = s_dma_err;
        err =
            bm_dma_config(&s_m2m, (volatile void *)(uintptr_t)s, s_dma_buf, (uint16_t)DMA64_CHUNK, bench_dma_cb, NULL);
        if (err == BM_OK) {
            err = bm_dma_start(2U, 1U);
        }
        for (uint32_t i = 0U; (i < DMA64_CHUNK) && (err == BM_OK); i++) {
            if (s_dma_done == d0) {
                iters++;
            }
            sw = crc_mpeg2_word(sw, s[i]);
        }
        if (err == BM_OK) {
            dma_wait(d0, e0);
            if (s_dma_done == d0) {
                err = (s_dma_err != e0) ? BM_ERR_HW : BM_ERR_TIMEOUT;
            }
        }
        if (err == BM_OK) {
            if (memcmp(s_dma_buf, s, sizeof s_dma_buf) != 0) {
                intact = false;
            }
            err = bm_crc_hw_continue(s_dma_buf, DMA64_CHUNK, k == 0U, &hw);
        }
    }
    r[0] = ((err == BM_OK) && intact) ? 1U : 0U;
    bm_put_le32(&r[1], hw);
    bm_put_le32(&r[5], sw);
    bm_put_le32(&r[9], iters);
    if (err != BM_OK) {
        return err;
    }
    return (intact && (hw == sw)) ? BM_OK : BM_ERR_HW;
}

/* A memory-to-memory stream whose source (the peripheral port in M2M mode)
 * is a reserved address: the bus error sets TEIF and the hardware clears
 * EN. Reply: TEIF seen, EN after, error counter increment, the status the
 * driver reported to its callback. */
static bm_err_t run_dma_teif(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    bm_dma_stream_stats_t s0;
    bm_dma_stream_stats_t s1;
    bm_dma_get_stats(2U, 1U, &s0);
    const uint32_t d0 = s_dma_done;
    const uint32_t e0 = s_dma_err;
    bm_err_t err = bm_dma_config(&s_m2m, s_dma_buf, &s_dma_buf[DMA64_CHUNK / 2U], 64U, bench_dma_cb, NULL);
    if (err == BM_OK) {
        err = bm_dma_test_set_par(2U, 1U, RESERVED_AHB1);
    }
    if (err == BM_OK) {
        err = bm_dma_irq_enable(2U, 1U, BM_PRIO_TEST);
    }
    if (err == BM_OK) {
        err = bm_dma_start(2U, 1U);
    }
    if (err == BM_OK) {
        dma_wait(d0, e0);
    }
    const bool en_after = bm_dma_busy(2U, 1U);
    bm_dma_get_stats(2U, 1U, &s1);
    bm_err_t status = err;
    if (err == BM_OK) {
        if (s_dma_err != e0) {
            status = BM_ERR_HW;
        } else if (s_dma_done != d0) {
            status = BM_OK;
        } else {
            status = BM_ERR_TIMEOUT;
        }
    }
    bm_ignore(bm_dma_stop(2U, 1U));
    const uint32_t inc = s1.transfer_errors - s0.transfer_errors;
    r[0] = (inc != 0U) ? 1U : 0U;
    r[1] = en_after ? 1U : 0U;
    bm_put_le32(&r[2], inc);
    r[6] = (uint8_t)(int8_t)status;
    return BM_OK; /* the outcome is in the reply */
}

/* ---- UART ---- */

static bm_err_t run_uart_set_baud(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    const uint32_t baud = bm_get_le32(a);
    if (bm_uart_brr(bm_clock_hz(BM_CLK_PCLK1), baud, NULL, NULL) != BM_OK) {
        return badarg(rl);
    }
    s_pending_baud = baud; /* applied by bm_bench_poll() after the reply */
    return BM_OK;
}

static volatile uint32_t s_echo_left;
static bm_uart_rx_consumer_t s_echo_prev;

/* RX consumer while echoing: bytes go straight back out until the count is
 * reached; the rest of that chunk goes to the protocol again. */
static void echo_rx(const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    const size_t left = (size_t)s_echo_left;
    if (len < left) {
        (void)bm_uart_write(data, len);
        s_echo_left = (uint32_t)(left - len);
        return;
    }
    (void)bm_uart_write(data, left);
    s_echo_left = 0U;
    (void)bm_uart_swap_rx(s_echo_prev);
    if ((len > left) && (s_echo_prev.cb != NULL)) {
        s_echo_prev.cb(&data[left], len - left, s_echo_prev.ctx);
    }
}

static bm_err_t run_uart_echo(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    const uint32_t n = bm_get_le32(a);
    if (n == 0U) {
        return badarg(rl);
    }
    if (s_echo_left != 0U) {
        return BM_ERR_BUSY;
    }
    /* The host sends only after it has this reply, which goes out on TX. */
    s_echo_left = n;
    const bm_uart_rx_consumer_t echo = {echo_rx, NULL};
    s_echo_prev = bm_uart_swap_rx(echo);
    return BM_OK;
}

static bm_err_t run_uart_rx_latency(const uint8_t *a, uint8_t *r, size_t *rl)
{
    if (a[0] > 1U) {
        return badarg(rl);
    }
    bm_uart_rx_latency_t l;
    bm_uart_get_rx_latency(&l);
    bm_put_le32(r, l.by_idle);
    bm_put_le32(&r[4], l.by_half);
    bm_put_le32(&r[8], l.by_complete);
    bm_put_le32(&r[12], l.by_poll);
    bm_put_le32(&r[16], l.worst_age_us);
    if (a[0] != 0U) {
        bm_uart_reset_rx_latency();
    }
    return BM_OK;
}

/* ---- logging ---- */

static bm_err_t run_log_ring_tear(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)r;
    (void)rl;
    bm_log_test_tear();
    return BM_OK;
}

/* Wait for room for one more line in the TX ring, so nothing is dropped. */
static void pace(void)
{
    const uint32_t t0 = bm_time_ms();
    while ((bm_uart_tx_free() < 128U) && !waited(t0, 100U)) {
        bm_wfi();
    }
}

static void emit_token(uint32_t i)
{
    switch (i % 3U) {
    case 0U:
        BM_LOG(BM_LOG_INFO, "adc vdda=%d mV temp=%d", (int32_t)(3300U - (i % 7U)), (int32_t)(251U + (i % 5U)));
        break;
    case 1U:
        BM_LOG(BM_LOG_INFO, "can rx id %x dlc %d", (uint32_t)(0x180U + (i % 16U)), (int32_t)8);
        break;
    default:
        BM_LOG(BM_LOG_INFO, "sensor %s state %d", "bme280", (int32_t)(i % 4U));
        break;
    }
}

static void emit_text(uint32_t i)
{
    switch (i % 3U) {
    case 0U:
        bm_app_print("adc vdda=%d mV temp=%d\r\n", (int)(3300U - (i % 7U)), (int)(251U + (i % 5U)));
        break;
    case 1U:
        bm_app_print("can rx id %x dlc %d\r\n", (unsigned)(0x180U + (i % 16U)), 8);
        break;
    default:
        bm_app_print("sensor %s state %d\r\n", "bme280", (int)(i % 4U));
        break;
    }
}

/* The same lines as tokenized LOG frames, then as text: bytes the UART put
 * on the wire for each form, and records or lines dropped. */
static bm_err_t run_log_text_vs_token(const uint8_t *a, uint8_t *r, size_t *rl)
{
    const uint32_t n = bm_get_le32(a);
    if ((n == 0U) || (n > 100000UL)) {
        return badarg(rl);
    }
    bm_uart_stats_t u0;
    bm_uart_stats_t u1;
    bm_uart_stats_t u2;
    bm_log_stats_t l0;
    bm_log_stats_t l1;
    bm_ignore(bm_uart_flush(100U));
    bm_uart_get_stats(&u0);
    bm_log_get_stats(&l0);
    for (uint32_t i = 0U; i < n; i++) {
        pace();
        emit_token(i);
    }
    const bm_err_t e1 = bm_uart_flush(1000U);
    bm_uart_get_stats(&u1);
    bm_log_get_stats(&l1);
    uint32_t text_drops = 0U;
    for (uint32_t i = 0U; i < n; i++) {
        bm_uart_stats_t before;
        bm_uart_stats_t after;
        pace();
        bm_uart_get_stats(&before);
        emit_text(i);
        bm_uart_get_stats(&after);
        if (after.tx_dropped != before.tx_dropped) {
            text_drops++;
        }
    }
    const bm_err_t e2 = bm_uart_flush(1000U);
    bm_uart_get_stats(&u2);
    bm_put_le32(r, u1.tx_bytes - u0.tx_bytes);
    bm_put_le32(&r[4], u2.tx_bytes - u1.tx_bytes);
    bm_put_le32(&r[8], (l1.dropped - l0.dropped) + text_drops);
    return (e1 != BM_OK) ? e1 : e2;
}

static bm_err_t run_log_swo(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    if (a[0] > 1U) {
        return badarg(rl);
    }
    /* The debugger enables ITM port 1 and the SWO pin (TRACE_IOEN). */
    bm_log_enable_itm(a[0] != 0U);
    return BM_OK;
}

/* ---- I2C and the BME280 ---- */

static bm_err_t run_i2c_speed(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    if (a[0] > 1U) {
        return badarg(rl);
    }
    return bm_i2c_init((a[0] != 0U) ? BM_I2C_STANDARD_88K : BM_I2C_FAST_400K);
}

static bm_err_t run_i2c_soak(const uint8_t *a, uint8_t *r, size_t *rl)
{
    const uint32_t n = bm_get_le32(a);
    const uint8_t addr = a[4];
    if ((n == 0U) || (n > 10000000UL) || (addr > 0x7FU)) {
        return badarg(rl);
    }
    uint32_t done = 0U;
    uint32_t failed = 0U;
    uint8_t d[8];
    for (; done < n; done++) {
        if (bme_burst(addr, d) != BM_OK) {
            failed++;
        }
    }
    bm_put_le32(r, done);
    bm_put_le32(&r[4], failed);
    return BM_OK;
}

static bm_err_t run_bme_stream(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    if (a[0] > 1U) {
        return badarg(rl);
    }
    s_bme_stream = (a[0] != 0U);
    return BM_OK;
}

static bm_err_t run_bme_cycles(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    const bme280_t *dev = bm_periph_bme();
    if (dev == NULL) {
        return BM_ERR_STATE;
    }
    uint8_t d[8];
    bm_err_t err = bme_burst(dev->addr7, d);
    int32_t adc_p = 0;
    int32_t adc_t = 0;
    int32_t adc_h = 0;
    if (err == BM_OK) {
        err = bme280_parse_raw(d, &adc_p, &adc_t, &adc_h);
    }
    if (err != BM_OK) {
        return err;
    }
    uint32_t lo[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    uint32_t hi[3] = {0U, 0U, 0U};
    static volatile uint32_t sink;
    for (uint32_t k = 0U; k < BME_SAMPLES; k++) {
        int32_t t_fine = 0;
        uint32_t c[3];
        uint32_t c0 = bm_dwt_cycles();
        sink = (uint32_t)bme280_comp_temp(&dev->calib, adc_t, &t_fine);
        c[0] = bm_dwt_cycles() - c0;
        c0 = bm_dwt_cycles();
        sink = bme280_comp_press(&dev->calib, adc_p, t_fine);
        c[1] = bm_dwt_cycles() - c0;
        c0 = bm_dwt_cycles();
        sink = bme280_comp_hum(&dev->calib, adc_h, t_fine);
        c[2] = bm_dwt_cycles() - c0;
        for (uint32_t f = 0U; f < 3U; f++) {
            lo[f] = (c[f] < lo[f]) ? c[f] : lo[f];
            hi[f] = (c[f] > hi[f]) ? c[f] : hi[f];
        }
    }
    (void)sink;
    for (uint32_t f = 0U; f < 3U; f++) {
        bm_put_le32(&r[f * 8U], lo[f]);
        bm_put_le32(&r[(f * 8U) + 4U], hi[f]);
    }
    return BM_OK;
}

/* ---- CAN ---- */

static bm_err_t run_can_bitrate(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    const uint32_t rate = bm_get_le32(a);
    if ((rate < 10000UL) || (rate > 1000000UL)) {
        return badarg(rl);
    }
    return bm_can_init(rate, BM_CAN_MODE_NORMAL, s_can_all, 2U);
}

static bm_err_t run_can_esr(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    bm_put_le32(r, BM_RD(BM_CAN1->ESR));
    return BM_OK;
}

/* Leaving init mode needs 11 recessive bits on PD0; without the pull-up a
 * disconnected RX never gives them, so the bounded wait must end it. */
static bm_err_t run_can_reinit(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    if (a[0] > 1U) {
        return badarg(rl);
    }
    bm_gpio_cfg_t c = *bm_board_pin(BM_PIN_CAN1_RX);
    c.pull = (a[0] != 0U) ? BM_GPIO_PULL_UP : BM_GPIO_PULL_NONE;
    bm_err_t err = bm_gpio_config(&c);
    if (err == BM_OK) {
        err = bm_can_init(500000UL, BM_CAN_MODE_NORMAL, s_can_all, 2U);
    }
    return err;
}

/* ---- timers, CRC, flash ---- */

static bm_err_t run_ic_status(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    bm_ic_stats_t s;
    bm_ic_get_stats(&s);
    r[0] = (uint8_t)(int8_t)s.last_result;
    bm_put_le32(&r[1], s.overcaptures);
    return BM_OK;
}

static volatile uint32_t s_crc_isr_calls;
static volatile uint32_t s_crc_isr_busy;
static volatile bm_err_t s_crc_isr_last;

static void crc_isr(void *ctx)
{
    (void)ctx;
    static const uint32_t words[2] = {0x31323334UL, 0x35363738UL};
    uint32_t out = 0U;
    const bm_err_t e = bm_crc_hw(words, 2U, &out);
    s_crc_isr_last = e;
    if (e == BM_ERR_BUSY) {
        s_crc_isr_busy++;
    }
    s_crc_isr_calls++;
}

/* Main computes the check value over and over while a 100 kHz timer
 * interrupt tries the unit, until one attempt lands while main holds the
 * lock. Reply: the ISR's status (BUSY once that happened) and main's
 * result (the first wrong one, if any). */
static bm_err_t run_crc_busy(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    s_crc_isr_calls = 0U;
    s_crc_isr_busy = 0U;
    s_crc_isr_last = BM_OK;
    bm_err_t err = bm_tim_periodic_start(CRC_ISR_HZ, crc_isr, NULL);
    uint32_t main_crc = 0U;
    bool wrong = false;
    const uint32_t t0 = bm_time_ms();
    for (uint32_t i = 0U; (err == BM_OK) && (s_crc_isr_busy == 0U) && (i < 200000UL) && !waited(t0, 1000U); i++) {
        uint32_t c = 0U;
        err = bm_crc_hw_bytes_be((const uint8_t *)"123456789", 9U, &c);
        if (!wrong) {
            main_crc = c;
            wrong = (err == BM_OK) && (c != CRC_CHECK_VALUE);
        }
    }
    bm_tim_periodic_stop();
    bm_err_t isr_status = BM_ERR_STATE; /* the interrupt never ran */
    if (s_crc_isr_busy != 0U) {
        isr_status = BM_ERR_BUSY;
    } else if (s_crc_isr_calls != 0U) {
        isr_status = s_crc_isr_last;
    } else {
        /* stays BM_ERR_STATE */
    }
    r[0] = (uint8_t)(int8_t)isr_status;
    bm_put_le32(&r[1], main_crc);
    return err;
}

/* Raw program of one word in sector 11 with a deliberate fault (test hook
 * in the flash driver): 1 PG with SER and SNB 11 still set, 2 a word at an
 * odd address that crosses a 128-bit row, 3 PSIZE x8 for a 32-bit write.
 * Reply: the driver's status and FLASH_SR after its clear. */
static bm_err_t run_flash_inject(const uint8_t *a, uint8_t *r, size_t *rl)
{
    const uint8_t kind = a[0];
    if ((kind < 1U) || (kind > 3U)) {
        return badarg(rl);
    }
    const uint32_t base = bm_flash_sector_addr(BM_FLASH_TEST_SECTOR);
    const uint32_t end = base + bm_flash_sector_size(BM_FLASH_TEST_SECTOR);
    bm_err_t st;
    if (kind == 1U) {
        st = bm_flash_test_raw_program(end - 4U, 0x5A5A5A5AUL, (uint32_t)BM_FLASH_PSIZE_X32, true);
    } else if (kind == 2U) {
        /* Debug builds trap unaligned accesses (BM-FLT-10): allow this one. */
        const uint32_t ccr = BM_RD(BM_SCB->CCR);
        BM_CLR(BM_SCB->CCR, BM_SCB_CCR_UNALIGN_TRP);
        st = bm_flash_test_raw_program(end - 0x11U, 0x5A5A5A5AUL, (uint32_t)BM_FLASH_PSIZE_X32, false);
        BM_WR(BM_SCB->CCR, ccr);
    } else {
        st = bm_flash_test_raw_program(end - 4U, 0x5A5A5A5AUL, (uint32_t)BM_FLASH_PSIZE_X8, false);
    }
    r[0] = (uint8_t)(int8_t)st;
    bm_put_le32(&r[1], BM_RD(BM_FLASHIF->SR));
    return BM_OK; /* the outcome is in the reply */
}

/* ---- watchdogs and supervision ---- */

static bm_err_t run_iwdg_timeout_trace(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    const uint32_t ms = bm_get_le32(a);
    if ((ms == 0U) || (ms > 30000UL) || (a[4] > 1U)) {
        return badarg(rl);
    }
    uint32_t hz = BM_LSI_NOMINAL_HZ;
    bm_err_t err = BM_OK;
    if (a[4] != 0U) {
        err = bm_lsi_measure(&hz);
    }
    if (err == BM_OK) {
        err = tp_config(2U);
    }
    if (err != BM_OK) {
        return err;
    }
    bm_iwdg_set_lsi_hz(hz);
    bm_periph_block_checkin(true); /* no refresh after the last pulse */
    err = bm_iwdg_start(ms);
    for (uint32_t i = 0U; (i < IWDG_TRACE_PULSES) && (err == BM_OK); i++) {
        tp_write(2U, true); /* the rising edge marks the refresh */
        bm_iwdg_refresh();
        bm_delay_us(10U);
        tp_write(2U, false);
        if ((i + 1U) < IWDG_TRACE_PULSES) {
            const uint32_t t0 = bm_time_ms();
            while (!waited(t0, ms / 2U)) {
                bm_wfi();
            }
        }
    }
    return err;
}

static bm_err_t run_iwdg_reload_stop(const uint8_t *a, uint8_t *r, size_t *rl)
{
    const uint32_t n = bm_get_le32(a);
    if ((n == 0U) || (n > 100000UL)) {
        return badarg(rl);
    }
    uint32_t done = 0U;
    bm_err_t err = bm_iwdg_start(4000U);
    if (err == BM_OK) {
        err = bm_rtc_wakeup_every(1U);
    }
    while ((err == BM_OK) && (done < n)) {
        /* A new reload (two values in turn), then Stop at once: the Stop
         * path waits for PVU and RVU first (BM-WDG-03). */
        err = bm_iwdg_reload(((done & 1U) != 0U) ? 4000U : 3500U);
        uint32_t by = 0U;
        if (err == BM_OK) {
            err = stop_until(true, false, (uint32_t)BM_WAKE_RTC, &by);
        }
        bm_ignore(bm_rtc_resync());
        if (err == BM_OK) {
            done++;
        }
    }
    bm_ignore(bm_rtc_wakeup_stop());
    bm_put_le32(r, done);
    return err;
}

static bm_err_t run_sup_breadcrumb(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    uint32_t registered = 0U;
    uint32_t checked_in = 0U;
    bm_sup_breadcrumb(&registered, &checked_in);
    bm_put_le32(r, registered);
    bm_put_le32(&r[4], checked_in);
    return BM_OK;
}

/* ---- RTC and backup domain ---- */

/* With backup domain access on, only the RTC write protection (WPR) stands
 * between a write and RTC_TR; outside init mode the write must not land. */
static bm_err_t run_rtc_lock_check(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    bm_bkp_unlock();
    const uint32_t isr = BM_RD(BM_RTC->ISR);
    const uint32_t before = BM_RD(BM_RTC->TR);
    const uint32_t written = (before & 0x007F7F7FUL) ^ 0x00100000UL; /* hour tens toggled */
    BM_WR(BM_RTC->TR, written);
    bm_delay_us(100U); /* several RTCCLK periods for a shadow update */
    const uint32_t after = BM_RD(BM_RTC->TR);
    r[0] = ((isr & BM_RTC_ISR_INITF) != 0U) ? 1U : 0U;
    bm_put_le32(&r[1], before);
    bm_put_le32(&r[5], written);
    bm_put_le32(&r[9], after);
    return BM_OK;
}

static bm_err_t run_rtc_config(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    const uint8_t src = a[0];
    if (((src != (uint8_t)BM_RTC_SRC_LSE) && (src != (uint8_t)BM_RTC_SRC_LSI)) || (a[1] > 1U)) {
        return badarg(rl);
    }
    uint32_t hz = BM_LSI_NOMINAL_HZ;
    if (a[1] != 0U) {
        const bm_err_t merr = bm_lsi_measure(&hz);
        if (merr != BM_OK) {
            return merr;
        }
    }
    bm_rtc_set_lsi_hz(hz);
    const bm_err_t err = bm_rtc_select((bm_rtc_src_t)src);
    g_bm_app_rtc_src = (uint8_t)bm_rtc_source();
    return err;
}

static uint32_t bkp_pattern(uint32_t i)
{
    return 0xA5C30000UL | (i << 8) | (~i & 0xFFUL);
}

static bm_err_t run_bkpsram_pattern(const uint8_t *a, uint8_t *r, size_t *rl)
{
    const uint8_t op = a[0];
    if ((op < 1U) || (op > 4U)) {
        return badarg(rl);
    }
    *rl = 0U;
    if (op == 3U) {
        return bm_bkpsram_retention(true);
    }
    if (op == 4U) {
        return bm_bkpsram_retention(false);
    }
    bm_bkpsram_enable();
    bkp_test_t *t = BM_PERIPH(bkp_test_t, BM_BKPSRAM_BASE_ADDR + BM_BKPSRAM_TEST_OFF);
    const uint32_t words = BM_BKPSRAM_TEST_LEN / 4U;
    if (op == 1U) {
        for (uint32_t i = 0U; i < words; i++) {
            t->w[i] = bkp_pattern(i);
        }
        bm_dsb();
        return BM_OK;
    }
    uint32_t ok = 0U;
    for (uint32_t i = 0U; i < words; i++) {
        if (t->w[i] == bkp_pattern(i)) {
            ok++;
        }
    }
    bm_put_le32(r, ok);
    bm_put_le32(&r[4], words);
    *rl = 8U;
    return BM_OK;
}

/* ---- power ---- */

static bm_err_t run_pwr_audit(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    for (uint32_t p = 0U; p < (uint32_t)BM_PORT_COUNT; p++) {
        bm_put_le32(&r[p * 4U], BM_RD(BM_GPIO_REGS(p)->MODER));
    }
    bm_put_le32(&r[36], BM_RD(BM_RCC->AHB1ENR));
    bm_put_le32(&r[40], BM_RD(BM_RCC->APB1ENR));
    bm_put_le32(&r[44], BM_RD(BM_RCC->APB2ENR));
    bm_put_le32(&r[48], BM_RD(BM_DBGMCU->CR));
    return BM_OK;
}

static bm_err_t run_run_hold(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    const uint32_t s = bm_get_le32(a);
    if (s > HOLD_MAX_S) {
        return badarg(rl);
    }
    const uint32_t t0 = bm_time_ms();
    while (!waited(t0, s * 1000U)) {
        /* busy at 168 MHz, no WFI */
    }
    return BM_OK;
}

static bm_err_t run_sleep_hold(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)r;
    const uint32_t s = bm_get_le32(a);
    if (s > HOLD_MAX_S) {
        return badarg(rl);
    }
    const uint32_t t0 = bm_time_ms();
    while (!waited(t0, s * 1000U)) {
        bm_pwr_sleep(false); /* the 1 ms tick wakes it */
    }
    return BM_OK;
}

static void tr_tp2_high(void)
{
    tp_write(2U, true);
}

static void tr_tp2_low(void)
{
    tp_write(2U, false);
}

static void tr_tp3_pulse(void)
{
    tp_write(3U, true);
    bm_delay_us(1U);
    tp_write(3U, false);
}

/* Stop with LPDS and FPDS as asked, woken by the RTC after s seconds or, for
 * s = 0, by a falling edge on PA3 (USART2 RX) through EXTI 3. */
static bm_err_t run_stop_hold(const uint8_t *a, uint8_t *r, size_t *rl)
{
    const uint32_t s = bm_get_le32(&a[2]);
    if ((a[0] > 1U) || (a[1] > 1U) || (a[6] > 1U) || (s > HOLD_MAX_S)) {
        return badarg(rl);
    }
    bm_err_t err;
    uint32_t want;
    if (s != 0U) {
        want = (uint32_t)BM_WAKE_RTC;
        err = bm_rtc_wakeup_every(s);
    } else {
        want = (uint32_t)BM_WAKE_UART;
        err = bm_exti_config(3U, BM_PORT_A, BM_EXTI_FALLING, NULL, NULL);
        if (err == BM_OK) {
            err = bm_exti_irq_enable(3U, BM_PRIO_TEST);
        }
    }
    if ((err == BM_OK) && (a[6] != 0U)) {
        err = tp_config(2U);
        if (err == BM_OK) {
            err = tp_config(3U);
        }
        if (err == BM_OK) {
            bm_pwr_set_stop_trace(tr_tp2_high, tr_tp2_low, tr_tp3_pulse);
        }
    }
    uint32_t by = 0U;
    if (err == BM_OK) {
        err = stop_until(a[0] != 0U, a[1] != 0U, want, &by);
    }
    bm_pwr_set_stop_trace(NULL, NULL, NULL);
    bm_ignore(bm_rtc_resync());
    if (s != 0U) {
        bm_ignore(bm_rtc_wakeup_stop());
    } else {
        bm_exti_release(3U);
    }
    r[0] = (uint8_t)by;
    return err;
}

/* ---- FPU context and interrupt entry ---- */

static volatile uint32_t s_fpu_case = 3U; /* 0 to 2: case being measured; 3: none */
static volatile uint32_t s_fpu_n;
static volatile uint32_t s_fpu_min[3];
static volatile uint32_t s_fpu_max[3];
static volatile uint32_t s_fpu_first;
static volatile float s_fpu_isr_f = 1.0f;
static volatile float s_fpu_main_f = 1.0f;

/* TIM14 update: the cycles since the update event, read first, are the
 * entry latency; in case 2 the first FPU instruction pays the lazy save of
 * S0 to S15 and FPSCR. */
static void fpu_isr(void *ctx)
{
    (void)ctx;
    const uint32_t lat = bm_tim_periodic_cycles();
    const uint32_t c0 = bm_dwt_cycles();
    const uint32_t k = s_fpu_case;
    if ((k > 2U) || (s_fpu_n >= FPU_EVENTS)) {
        return;
    }
    if (k == 2U) {
        s_fpu_isr_f = s_fpu_isr_f * 1.0001f;
        const uint32_t first = lat + (bm_dwt_cycles() - c0);
        if (first < s_fpu_first) {
            s_fpu_first = first;
        }
    }
    if (lat < s_fpu_min[k]) {
        s_fpu_min[k] = lat;
    }
    if (lat > s_fpu_max[k]) {
        s_fpu_max[k] = lat;
    }
    s_fpu_n++;
}

static bm_err_t run_fpu_latency(const uint8_t *a, uint8_t *r, size_t *rl)
{
    (void)a;
    (void)rl;
    for (uint32_t k = 0U; k < 3U; k++) {
        s_fpu_min[k] = UINT32_MAX;
        s_fpu_max[k] = 0U;
    }
    s_fpu_first = UINT32_MAX;
    s_fpu_case = 3U;
    bm_err_t err = bm_tim_periodic_start(FPU_HZ, fpu_isr, NULL);
    bool complete = true;
    for (uint32_t k = 0U; (k < 3U) && (err == BM_OK); k++) {
        if (k == 0U) {
            /* No FPU context: clear FPCA, then only integer code runs. */
            bm_set_control(bm_get_control() & ~BM_CONTROL_FPCA);
        } else {
            /* One FPU instruction in thread mode sets FPCA. */
            s_fpu_main_f = s_fpu_main_f + 1.0f;
        }
        s_fpu_n = 0U;
        s_fpu_case = k;
        const uint32_t t0 = bm_time_ms();
        while ((s_fpu_n < FPU_EVENTS) && !waited(t0, 1000U)) {
            (void)bm_dwt_cycles(); /* busy, no WFI: sleep would add wake-up time */
        }
        s_fpu_case = 3U;
        if (s_fpu_n < FPU_EVENTS) {
            complete = false;
        }
    }
    bm_tim_periodic_stop();
    for (uint32_t k = 0U; k < 3U; k++) {
        bm_put_le32(&r[k * 8U], (s_fpu_min[k] == UINT32_MAX) ? 0U : s_fpu_min[k]);
        bm_put_le32(&r[(k * 8U) + 4U], s_fpu_max[k]);
    }
    bm_put_le32(&r[24], (s_fpu_first == UINT32_MAX) ? 0U : s_fpu_first);
    bm_put_le32(&r[28], BM_RD(BM_FPU->FPCCR));
    if (err != BM_OK) {
        return err;
    }
    return complete ? BM_OK : BM_ERR_TIMEOUT;
}

/* ---- dispatch ---- */

static const bench_cmd_t s_cmds[] = {
    {BM_TR_BOOT_TRACE, 1U, 0U, run_boot_trace},
    {BM_TR_MCO1, 1U, 0U, run_mco1},
    {BM_TR_GPIO_TOGGLE_STRESS, 4U, 12U, run_gpio_toggle_stress},
    {BM_TR_GPIO_LOCK_PROBE, 0U, 8U, run_gpio_lock_probe},
    {BM_TR_GPIO_RECONFIG_LEDS, 4U, 0U, run_gpio_reconfig_leds},
    {BM_TR_EXTI_LOOP_COUNT, 8U, 12U, run_exti_loop_count},
    {BM_TR_IRQ_LATENCY, 5U, 8U, run_irq_latency},
    {BM_TR_TIME_PULSE, 8U, 0U, run_time_pulse},
    {BM_TR_DELAY_PULSE, 8U, 0U, run_delay_pulse},
    {BM_TR_DMA_M2M_64K, 0U, 13U, run_dma_m2m_64k},
    {BM_TR_DMA_TEIF, 0U, 7U, run_dma_teif},
    {BM_TR_UART_SET_BAUD, 4U, 0U, run_uart_set_baud},
    {BM_TR_UART_ECHO, 4U, 0U, run_uart_echo},
    {BM_TR_UART_RX_LATENCY, 1U, 20U, run_uart_rx_latency},
    {BM_TR_LOG_RING_TEAR, 0U, 0U, run_log_ring_tear},
    {BM_TR_LOG_TEXT_VS_TOKEN, 4U, 12U, run_log_text_vs_token},
    {BM_TR_LOG_SWO, 1U, 0U, run_log_swo},
    {BM_TR_I2C_SPEED, 1U, 0U, run_i2c_speed},
    {BM_TR_I2C_SOAK, 5U, 8U, run_i2c_soak},
    {BM_TR_BME_STREAM, 1U, 0U, run_bme_stream},
    {BM_TR_BME_CYCLES, 0U, 24U, run_bme_cycles},
    {BM_TR_CAN_BITRATE, 4U, 0U, run_can_bitrate},
    {BM_TR_CAN_ESR, 0U, 4U, run_can_esr},
    {BM_TR_CAN_REINIT, 1U, 0U, run_can_reinit},
    {BM_TR_IC_STATUS, 0U, 5U, run_ic_status},
    {BM_TR_CRC_BUSY, 0U, 5U, run_crc_busy},
    {BM_TR_FLASH_INJECT, 1U, 5U, run_flash_inject},
    {BM_TR_IWDG_TIMEOUT_TRACE, 5U, 0U, run_iwdg_timeout_trace},
    {BM_TR_IWDG_RELOAD_STOP, 4U, 4U, run_iwdg_reload_stop},
    {BM_TR_SUP_BREADCRUMB, 0U, 8U, run_sup_breadcrumb},
    {BM_TR_RTC_LOCK_CHECK, 0U, 13U, run_rtc_lock_check},
    {BM_TR_RTC_CONFIG, 2U, 0U, run_rtc_config},
    {BM_TR_BKPSRAM_PATTERN, 1U, 8U, run_bkpsram_pattern},
    {BM_TR_PWR_AUDIT, 0U, 52U, run_pwr_audit},
    {BM_TR_RUN_HOLD, 4U, 0U, run_run_hold},
    {BM_TR_SLEEP_HOLD, 4U, 0U, run_sleep_hold},
    {BM_TR_STOP_HOLD, 7U, 1U, run_stop_hold},
    {BM_TR_FPU_LATENCY, 0U, 32U, run_fpu_latency},
};

static const bench_cmd_t *find(uint8_t id)
{
    for (size_t i = 0U; i < (sizeof s_cmds / sizeof s_cmds[0]); i++) {
        if (s_cmds[i].id == id) {
            return &s_cmds[i];
        }
    }
    return NULL;
}

bool bm_bench_serves(uint8_t id)
{
    return find(id) != NULL;
}

bool bm_bench_lengths(uint8_t id, size_t *args, size_t *reply)
{
    const bench_cmd_t *c = find(id);
    if (c == NULL) {
        return false;
    }
    *args = c->args;
    *reply = c->reply;
    return true;
}

bm_err_t bm_bench_test_run(uint8_t id, const uint8_t *b, size_t len, uint8_t *r, size_t *rl)
{
    *rl = 0U;
    const bench_cmd_t *c = find(id);
    if (c == NULL) {
        return BM_ERR_UNSUPPORTED;
    }
    if ((len == 0U) || ((len - 1U) != c->args)) {
        return BM_ERR_BADARG;
    }
    (void)memset(r, 0, c->reply);
    *rl = c->reply;
    return c->fn(&b[1], r, rl);
}

void bm_bench_init(void)
{
    bm_ignore(bm_time_add_hook(bench_tick));
}

void bm_bench_poll(void)
{
    const uint32_t baud = s_pending_baud;
    if (baud != 0U) {
        s_pending_baud = 0U;
        bm_ignore(bm_uart_flush(50U)); /* the reply leaves at the old rate */
        const bm_err_t err = bm_uart_set_baud(baud);
        if (err != BM_OK) {
            BM_LOG(BM_LOG_WARN, "baud %u: %d", baud, (int32_t)err);
        }
    }
    if (s_bme_stream) {
        /* Back-to-back burst reads for about a millisecond per pass, so the
         * bus stays busy while the protocol is still served. */
        const uint32_t t0 = bm_time_ms();
        uint8_t d[8];
        for (uint32_t i = 0U; (i < 4U) && (bm_time_ms() == t0); i++) {
            bm_ignore(bme_burst(BM_BME280_ADDR7, d));
        }
    }
}

#endif /* !BM_RELEASE */
