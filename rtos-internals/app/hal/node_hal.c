/*
 * node_hal.c - interim register-level access for the node (see node_hal.h).
 * Register maps from RM0090: RCC section 7, GPIO 8, EXTI 12, I2C 27, SPI
 * 28, bxCAN 32, IWDG 21, RTC 26, PWR 5, DBGMCU 38; Cortex-M4 DWT from the
 * ARMv7-M ARM C1.8. Sensor registers from the LIS3DSH, LIS302DL and BME280
 * datasheets.
 */
#include "node_hal.h"

#include <stddef.h>
#include <string.h>

#include "bm_acc.h"
#include "bm_can.h"
#include "bm_exti.h"
#include "bm_i2c.h"
#include "bm_nvic.h"
#include "bm_pwr.h"
#include "bm_regs.h"
#include "bm_rtc.h"
#include "bm_sys.h"
#include "bm_tim.h"
#include "bm_uart.h"
#include "bm_wdg.h"
#include "bme280.h"
#include "boot_share.h"
#include "can_ids.h"
#include "crc32.h"
#include "irq_prio.h"

#define R32(a)       (*(volatile uint32_t *)(a))
#define RCC          0x40023800u
#define RCC_AHB1ENR  R32(RCC + 0x30u)
#define RCC_APB1ENR  R32(RCC + 0x40u)
#define RCC_APB2ENR  R32(RCC + 0x44u)
#define RCC_BDCR     R32(RCC + 0x70u)
#define RCC_CSR      R32(RCC + 0x74u)
#define GPIOA        0x40020000u
#define GPIOB        0x40020400u
#define GPIOD        0x40020C00u
#define GPIOE        0x40021000u
#define MODER(p)     R32((p) + 0x00u)
#define OTYPER(p)    R32((p) + 0x04u)
#define OSPEEDR(p)   R32((p) + 0x08u)
#define PUPDR(p)     R32((p) + 0x0Cu)
#define IDR(p)       R32((p) + 0x10u)
#define BSRR(p)      R32((p) + 0x18u)
#define AFR(p, n)    R32((p) + 0x20u + 4u * ((n) / 8u))
#define NVIC_ISER(n) R32(0xE000E100u + 4u * (n))
#define NVIC_IPR(n)  (*(volatile uint8_t *)(0xE000E400u + (n)))
#define SCB_AIRCR    R32(0xE000ED0Cu)
#define SCB_SCR      R32(0xE000ED10u)
#define DEMCR        R32(0xE000EDFCu)
#define DWT_CTRL     R32(0xE0001000u)
#define DWT_CYCCNT   R32(0xE0001004u)

static void pin_mode(uint32_t port, uint32_t pin, uint32_t mode, uint32_t af)
{
    MODER(port) = (MODER(port) & ~(3u << (2u * pin))) | (mode << (2u * pin));
    if (mode == 2u) {
        uint32_t sh = 4u * (pin % 8u);
        AFR(port, pin) = (AFR(port, pin) & ~(0xFu << sh)) | (af << sh);
    }
}

/* ---- pins and trace ---------------------------------------------------- */

static uint32_t isr_depth;

void hal_pins_init(void)
{
    RCC_AHB1ENR |= (1u << 0) | (1u << 1) | (1u << 3) | (1u << 4) | (1u << 18); /* A B D E BKPSRAM */
    __asm volatile("dsb");
    for (uint32_t p = 8; p <= 13; p++) {
        pin_mode(GPIOE, p, 1u, 0u); /* trace PE8..PE13 */
    }
    OSPEEDR(GPIOE) |= 0xFFFu << 16;
    for (uint32_t p = 12; p <= 15; p++) {
        pin_mode(GPIOD, p, 1u, 0u); /* LEDs */
    }
    pin_mode(GPIOD, 4, 1u, 0u); /* CS43L22 reset held low (FW-PWR-05) */
    BSRR(GPIOD) = 1u << (4 + 16);
    pin_mode(GPIOA, 0, 0u, 0u); /* user button, polled */
}

void hal_trace_task(uint8_t id)
{
    BSRR(GPIOE) = ((uint32_t)(id & 7u) << 8) | ((~(uint32_t)id & 7u) << (8 + 16));
}

void hal_trace_isr(bool on)
{
    if (on) {
        if (isr_depth++ == 0u) {
            BSRR(GPIOE) = 1u << 11;
        }
    } else if (isr_depth > 0u && --isr_depth == 0u) {
        BSRR(GPIOE) = 1u << (11 + 16);
    }
}

void hal_trace_tick(void)
{
    BSRR(GPIOE) = 1u << 12;
    BSRR(GPIOE) = 1u << (12 + 16);
}

void hal_trace_sleep(bool asleep) { BSRR(GPIOE) = asleep ? 1u << (12 + 16) : 1u << 12; }
void hal_marker(bool on) { BSRR(GPIOE) = on ? 1u << 13 : 1u << (13 + 16); }

void hal_leds(uint32_t set, uint32_t clear)
{
    BSRR(GPIOD) = ((set & 0xFu) << 12) | ((clear & 0xFu) << (12 + 16));
}

/* ---- core ------------------------------------------------------------- */

void hal_dwt_init(void)
{
    DEMCR |= 1u << 24; /* TRCENA */
    DWT_CYCCNT = 0u;
    DWT_CTRL |= 1u;
}

uint32_t hal_cycles32(void) { return DWT_CYCCNT; }

static uint8_t reset_cause = RESET_CAUSE_UNKNOWN;

/* RCC_CSR flags (RM0090 7.3.21): read once, then clear with RMVF. Under
 * repo 2's bootloader the flags are already cleared and the cause is in the
 * boot share; the live register wins when it still holds flags (no
 * bootloader ran, or a debugger reset straight into the slot). */
static void latch_reset_cause(void)
{
    uint32_t csr = RCC_CSR & 0xFE000000u;
    boot_share_t bs;
    if (csr == 0u && boot_share_parse((const uint8_t *)BOOT_SHARE_ADDR, crc32, &bs)) {
        reset_cause = reset_cause_from_bshr(bs.reset_cause); /* decoded by repo 2 */
    } else {
        reset_cause = reset_cause_from_csr(csr);
    }
    RCC_CSR |= 1u << 24; /* RMVF */
}

uint8_t hal_reset_cause(void)
{
    if (reset_cause == RESET_CAUSE_UNKNOWN) {
        latch_reset_cause();
    }
    return reset_cause;
}

void hal_unique_id(uint8_t out[12])
{
    const volatile uint8_t *uid = (const volatile uint8_t *)0x1FFF7A10u; /* RM0090 39.1 */
    for (int i = 0; i < 12; i++) {
        out[i] = uid[i];
    }
}

void hal_reset(uint8_t kind)
{
    if (kind == UDS_RESET_BOOTLOADER_RECOVERY) {
        /* The "PROG" magic in BKP0R asks repo 2's bootloader for recovery. */
        RCC_APB1ENR |= 1u << 28;        /* PWR */
        R32(0x40007000u) |= 1u << 8;    /* PWR_CR.DBP */
        R32(0x40002850u) = 0x50524F47u; /* RTC_BKP0R */
    }
    __asm volatile("dsb");
    SCB_AIRCR = (0x05FAu << 16) | (SCB_AIRCR & 0x700u) | (1u << 2); /* SYSRESETREQ */
    __asm volatile("dsb");
    for (;;) {
    }
}

/* FW-OS-02: the boot-time check of the interrupt priority map. */
bool hal_nvic_priorities_ok(void)
{
    if (((SCB_AIRCR >> 8) & 7u) > 3u) {
        return false; /* PRIGROUP must leave the 4 implemented bits as preemption */
    }
    static const struct {
        uint8_t irq, prio;
    } map[] = {{20, BM_PRIO_CAN1_RX << 4}, {22, BM_PRIO_CAN1_SCE << 4}, {3, BM_PRIO_RTC << 4}};
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        if ((NVIC_IPR(map[i].irq) & 0xF0u) != map[i].prio) {
            return false;
        }
    }
    return true;
}

/* ---- IWDG through repo 1 (FW-WDG-04) ---------------------------------------
 * The timeout is chosen at the fastest LSI, 47 kHz (DS8626): 5.5 s there,
 * about 15 s at the slowest 17 kHz. bm_iwdg_calc picks prescaler and reload. */

void hal_iwdg_start(void)
{
#ifdef NODE_DEBUG
    bm_wdg_debug_freeze(true); /* DBG_IWDG_STOP: frozen under a debugger (FW-WDG-05) */
#endif
    bm_iwdg_set_lsi_hz(47000u);
    if (bm_iwdg_start(5500u) != BM_OK) {
        /* keep going: the supervisor still runs, and the reset cause after a
         * hang will show it */
    }
}

void hal_iwdg_kick(void) { bm_iwdg_refresh(); }

/* ---- bxCAN through repo 1 (500 kbit/s, TXFP chronological, ABOM) ---------
 * Repo 1 owns the CAN1 interrupt handlers and a 64-frame receive ring. Its
 * receive hook (v0.9.4) runs in the RX interrupt after the ring is updated;
 * the node's wake callback notifies isotp_rx, which drains the ring with
 * hal_can_drain() in task context. */

static hal_can_rx_fn can_rx;
static hal_can_wake_fn can_wake;

static void rx_hook(uint8_t fifo, uint32_t pending, void *ctx)
{
    (void)fifo;
    (void)pending; /* the task drains whatever is there */
    (void)ctx;
    if (can_wake != NULL) {
        can_wake();
    }
}

int hal_can_init(uint8_t node_index, hal_can_rx_fn rx, hal_can_wake_fn wake)
{
    can_rx = rx;
    can_wake = wake;
    bm_can_set_rx_hook(rx_hook, NULL); /* before bm_can_init, as repo 1 asks */
    /* FW-CAN-07: only the heartbeat, the functional ID and our request ID */
    const bm_can_filter_t f[3] = {
        {.id = CAN_ID_GW_HEARTBEAT, .mask = 0x7FFu, .ide = false, .fifo = 0},
        {.id = UDS_ID_FUNCTIONAL, .mask = 0x7FFu, .ide = false, .fifo = 0},
        {.id = UDS_ID_PHYS_REQ_BASE + node_index, .mask = 0x7FFu, .ide = false, .fifo = 0},
    };
    bm_can_set_auto_bus_off(true); /* FW-CAN-06: hardware recovery from bus-off */
    return bm_can_init(CAN_BITRATE, BM_CAN_MODE_NORMAL, f, 3) == BM_OK ? 0 : -1;
}

uint32_t hal_can_drain(void)
{
    bm_can_frame_t bf;
    uint8_t fmi, fifo;
    uint32_t n = 0;
    while (bm_can_receive_ex(&bf, &fmi, &fifo)) {
        /* fmi counts per FIFO; map it back to the filters[] of hal_can_init
         * (all three use FIFO 0 today, so this is the identity) */
        if (bf.ide || bf.rtr || can_rx == NULL || bm_can_filter_index(fifo, fmi) < 0) {
            continue;
        }
        can_frame_t f = {.id = (uint16_t)bf.id, .dlc = bf.dlc};
        memcpy(f.data, bf.data, sizeof f.data);
        bool woken = false;
        can_rx(&f, &woken);
        n++;
    }
    return n;
}

int hal_can_send(const can_frame_t *f)
{
    bm_can_frame_t bf = {.id = f->id, .ide = false, .rtr = false, .dlc = f->dlc};
    memcpy(bf.data, f->data, sizeof bf.data);
    return bm_can_send(&bf) == BM_OK ? 0 : -1; /* queued in order, never blocks */
}

bool hal_can_tx_pending(void) { return bm_can_tx_pending() != 0u; }

void hal_can_rx_loss(uint32_t *fifo_overruns, uint32_t *ring_drops)
{
    bm_can_stats_t st;
    bm_can_get_stats(&st);
    *fifo_overruns = st.fifo_overruns; /* bxCAN FOVR: a frame arrived with the 3-frame FIFO full */
    *ring_drops = st.rx_dropped;       /* repo 1's 64-frame ring was full */
}

uint32_t hal_can_busoff_count(void)
{
    bm_can_stats_t st;
    bm_can_get_stats(&st);
    return st.to_bus_off;
}

/* ---- sensors over polled SPI1 and I2C1 ----------------------------------- */

/* Accelerometer through repo 1's bm_acc service on SPI1 and PE3: WHO_AM_I
 * picks the LIS3DSH (0x3F) or LIS302DL (0x3B) backend (FW-ACC-01). On the
 * LIS3DSH, repo 1's FIFO mode (v0.9.5) runs it at 400 Hz with an 8-sample
 * watermark on INT1; each watermark is one SPI DMA burst and a callback at
 * BM_PRIO_SENSOR (FW-ACC-02, FW-ACC-03). The LIS302DL has no FIFO and stays
 * polled at 100 Hz. */
static const acc_ops_t *acc_ops;
static hal_acc_fifo_fn acc_fifo_cb;
static hal_acc_fifo_fn acc_quiet_cb; /* the FIFO consumer to restore after quiet mode */

static void acc_fifo_isr(const int16_t (*mg)[3], uint8_t n, uint8_t overrun, void *ctx)
{
    (void)ctx;
    if (acc_fifo_cb != NULL) {
        acc_fifo_cb(mg, n, overrun != 0u);
    }
}

int hal_acc_start_fifo(hal_acc_fifo_fn cb)
{
    if (acc_ops == NULL || acc_ops->enable_fifo == NULL) {
        return -1;
    }
    acc_fifo_cb = cb;
    if (acc_ops->init(400u, 2u) != BM_OK ||
        acc_ops->enable_fifo(HAL_ACC_WATERMARK, acc_fifo_isr, NULL) != BM_OK) {
        acc_fifo_cb = NULL;
        (void)acc_ops->init(100u, 2u); /* back to the polled path */
        return -1;
    }
    return 0;
}

void hal_acc_poll(uint32_t now_ms) { bm_acc_poll(now_ms); }

void hal_boot_ok(void) { bm_bkp_write(1u, 0u); } /* repo 1: DBP, read-back (ES0182 2.2.17) */

bool hal_uart_busy(void)
{
    /* the TX ring (free space equals its size when empty; 0 before init)
     * and the shift register (TC) */
    return bm_uart_tx_free() < BM_UART_TX_RING_SIZE ||
           (R32(0x40004400u) & (1u << 6)) == 0u; /* USART2_SR.TC, RM0090 30.6.1 */
}

int hal_acc_init(uint8_t *who)
{
    *who = 0;
    bm_err_t e = bm_acc_board_init();
    if (e != BM_OK) {
        return (int)e - 100; /* repo 1's error code, offset for the log */
    }
    acc_ops = bm_acc_probe(who);
    /* 100 Hz, +-2 g to start; hal_acc_start_fifo() moves the LIS3DSH to
     * 400 Hz with the FIFO */
    if (acc_ops == NULL || acc_ops->init(100u, 2u) != BM_OK) {
        acc_ops = NULL;
        return -1;
    }
    return 0;
}

int hal_acc_read(int16_t *x, int16_t *y, int16_t *z)
{
    int16_t mg[3];
    if (acc_ops == NULL || acc_ops->read_xyz_mg(mg) != BM_OK) {
        return -1;
    }
    *x = mg[0];
    *y = mg[1];
    *z = mg[2];
    return 0;
}

/* BME280 on I2C1 (PB6, PB9, AF4) through repo 1's I2C driver, with its
 * bus recovery, and bme280_init for the chip ID check and configuration
 * (FW-ENV-01, FW-ENV-02). The forced conversion is split into start and
 * fetch so env_task sleeps during the 10 ms instead of busy-waiting. */
static uint8_t bme_addr = 0x76u;
static bme280_t bme;

static bm_err_t bme_wr(void *ctx, uint8_t reg, uint8_t v)
{
    const uint8_t w[2] = {reg, v};
    bm_i2c_xfer_t x = {.addr7 = *(uint8_t *)ctx, .wr = w, .wr_len = 2};
    return bm_i2c_xfer(&x);
}

static bm_err_t bme_rd(void *ctx, uint8_t reg, uint8_t *out, size_t n)
{
    bm_i2c_xfer_t x = {.addr7 = *(uint8_t *)ctx, .wr = &reg, .wr_len = 1, .rd = out, .rd_len = n};
    return bm_i2c_xfer(&x);
}

static const bme280_bus_t bme_bus = {bme_wr, bme_rd, bm_delay_us, &bme_addr};

int hal_env_init(uint8_t *chip_id, uint8_t calib_a[26], uint8_t calib_b[7])
{
    static const bm_i2c_board_t board = {BM_PORT_B, 6, BM_PORT_B, 9, 4};
    *chip_id = 0;
    bm_i2c_set_board(&board);
    if (bm_i2c_init(BM_I2C_FAST_400K) != BM_OK) {
        return -1;
    }
    bm_err_t e = BM_ERR_STATE;
    for (bme_addr = 0x76u; bme_addr <= 0x77u; bme_addr++) {
        e = bme280_init(&bme, &bme_bus, bme_addr);
        if (e == BM_OK || bme.variant == BMP280_DETECTED) {
            break;
        }
    }
    (void)bme_rd(&bme_addr, 0xD0, chip_id, 1);
    if (e != BM_OK) {
        return -1; /* absent, or 0x58: a BMP280 sold as a BME280 */
    }
    if (bme_rd(&bme_addr, 0x88, calib_a, 26) != BM_OK ||
        bme_rd(&bme_addr, 0xE1, calib_b, 7) != BM_OK) {
        return -1;
    }
    (void)bme_wr(&bme_addr, 0xF5, 0x00); /* IIR off: filtering is done in firmware */
    return bme_wr(&bme_addr, 0xF2, 0x01) == BM_OK ? 0 : -1;
}

int hal_env_start(void)
{
    return bme_wr(&bme_addr, 0xF4, 0x25) == BM_OK ? 0 : -1; /* T x1, P x1, forced */
}

int hal_env_fetch(int32_t *adc_t, int32_t *adc_p, int32_t *adc_h)
{
    uint8_t d[8];
    if (bme_rd(&bme_addr, 0xF7, d, 8) != BM_OK) {
        if (bm_i2c_recover() != BM_OK) { /* nine clocks and a STOP (FW-ENV-06) */
            return -2;
        }
        return -1;
    }
    return bme280_parse_raw(d, adc_p, adc_t, adc_h) == BM_OK ? 0 : -1;
}

void hal_i2c_set_lock(void (*lock)(void), void (*unlock)(void))
{
    bm_i2c_set_lock_hooks(lock, unlock);
}

/* ---- RTC wakeup and Stop (repo 1: bm_rtc, bm_pwr, bm_lsi_measure) ----------
 * Repo 1 owns the RTC clock source (LSE when fitted, else the measured LSI),
 * Stop entry and the clock restore after wake. Its wake-up timer counts
 * whole seconds (bm_rtc_wakeup_every); tickless idle needs milliseconds, so
 * the one-shot load of WUTR at RTCCLK/16 stays here, on repo 1's register
 * map, EXTI and NVIC helpers. Repo 1's RTC_WKUP handler clears the flag. */

static uint32_t s_rtcclk = 32768u;
static bool s_rtc_ok;

void hal_rtc_init(void)
{
    uint32_t lsi = 0;
    if (bm_lsi_measure(&lsi) == BM_OK) {
        bm_rtc_set_lsi_hz(lsi); /* refused outside 10 to 60 kHz */
    }
    bm_rtc_src_t src = BM_RTC_SRC_NONE;
    s_rtc_ok = bm_rtc_init(&src) == BM_OK && src != BM_RTC_SRC_NONE;
    s_rtcclk = src == BM_RTC_SRC_LSE ? 32768u : (lsi >= 10000u && lsi <= 60000u ? lsi : 32000u);
    if (s_rtc_ok) {
        s_rtc_ok = bm_exti_config_internal(BM_EXTI_LINE_RTC_WKUP, BM_EXTI_RISING) == BM_OK &&
                   bm_nvic_enable_rtos(BM_IRQ_RTC_WKUP, BM_PRIO_RTC) == BM_OK;
    }
}

/* Milliseconds since midnight from repo 1's calendar read (double read,
 * sub-second field from SSR). */
static bool rtc_ms(uint32_t *out)
{
    bm_rtc_time_t t;
    if (bm_rtc_get(&t) != BM_OK) {
        return false;
    }
    *out = ((t.h * 60u + t.m) * 60u + t.s) * 1000u + t.ms;
    return true;
}

static bool wakeup_in(uint32_t counts)
{
    bm_bkp_unlock();
    BM_RTC->WPR = 0xCAu;
    BM_RTC->WPR = 0x53u;
    BM_CLR(BM_RTC->CR, BM_RTC_CR_WUTE | BM_RTC_CR_WUTIE);
    bool ok = bm_wait_reg(&BM_RTC->ISR, BM_RTC_ISR_WUTWF, BM_RTC_ISR_WUTWF, 2000u) == BM_OK;
    if (ok) {
        BM_WR(BM_RTC->WUTR, counts - 1u);
        BM_MOD(BM_RTC->CR, BM_RTC_CR_WUCKSEL_Msk, 0u); /* RTCCLK/16 */
        BM_WR(BM_RTC->ISR, BM_RD(BM_RTC->ISR) & ~BM_RTC_ISR_WUTF);
        BM_SET(BM_RTC->CR, BM_RTC_CR_WUTIE | BM_RTC_CR_WUTE);
    }
    BM_RTC->WPR = 0xFFu;
    return ok;
}

static void wakeup_off(void)
{
    BM_RTC->WPR = 0xCAu;
    BM_RTC->WPR = 0x53u;
    BM_CLR(BM_RTC->CR, BM_RTC_CR_WUTE | BM_RTC_CR_WUTIE);
    BM_RTC->WPR = 0xFFu;
}

/* Repo 1's Stop hooks: the trace pin shows the time in Stop. */
void bm_pwr_before_stop(void) { hal_trace_sleep(true); }
void bm_pwr_after_stop(void) { hal_trace_sleep(false); }

uint32_t hal_stop_sleep_ex(uint32_t ms, uint32_t sources, uint32_t *woke_by)
{
    *woke_by = 0;
    uint32_t counts = ms * (s_rtcclk / 16u) / 1000u;
    uint32_t t0 = 0, t1 = 0;
    if (!s_rtc_ok || counts == 0u || counts > 65536u || !rtc_ms(&t0) || !wakeup_in(counts)) {
        return 0u;
    }
    /* Repo 1 v0.9.5: for a CAN wake, EXTI 0 is lent from the accelerometer's
     * INT1 to CAN1 RX on PD0 for the length of the Stop; the frame that wakes
     * the core is lost. */
    bm_pwr_stop_cfg_t cfg = {.low_power_regulator = true, /* FW-PWR-01 */
                             .flash_power_down = false,
                             .wake_mask = BM_WAKE_RTC | sources};
    bm_err_t e = bm_pwr_stop(&cfg, woke_by); /* restores HSE and the PLL */
    wakeup_off();
    /* Since repo 1 v0.9.5 the caller resynchronises the RTC shadow
     * registers after the wake (RM0090 26.3.6: RSF before the next read). */
    if (e != BM_OK || bm_rtc_resync() != BM_OK || !rtc_ms(&t1)) {
        return 0u;
    }
    /* The time actually slept, from the calendar (resolution one ck_apre
     * period, 3.9 ms at 256 Hz); early wakes are no longer guessed. */
    uint32_t slept = t1 >= t0 ? t1 - t0 : t1 + 86400000u - t0;
    return slept > ms ? ms : slept;
}

uint32_t hal_stop_sleep(uint32_t ms)
{
    /* tickless idle: the RTC, console input and the CAN bus; the caller keeps
     * a Stop shorter than the accelerometer FIFO (os_hooks.c) */
    uint32_t by;
    return hal_stop_sleep_ex(ms, BM_WAKE_UART | BM_WAKE_CAN, &by);
}

/* Repo 1 starts a watermark burst (SPI DMA) from the INT1 interrupt (EXTI 0);
 * a register write from task context in the middle of a burst left the
 * driver's burst state stuck and every later edge ignored (found in Renode
 * with quiet mode). Hold EXTI 0 off, let a burst in flight finish on its DMA
 * interrupt, reconfigure, drop the stale pending edge, then allow it again. */
#define ACC_EXTI0_IRQ 6
static int hal_acc_quiet_locked(bool quiet, uint16_t motion_mg);
static int acc_int1_hold(bool hold)
{
    if (hold) {
        bm_nvic_disable(ACC_EXTI0_IRQ);
        bm_delay_us(1000u); /* a 31-sample burst takes about 0.1 ms */
        return 0;
    }
    bm_exti_clear(0u);
    bm_nvic_clear_pending(ACC_EXTI0_IRQ);
    return bm_exti_irq_enable(0u, BM_PRIO_SENSOR) == BM_OK ? 0 : -1;
}

int hal_acc_quiet(bool quiet, uint16_t motion_mg)
{
    if (acc_ops == NULL) {
        return -1;
    }
    (void)acc_int1_hold(true);
    int rc = hal_acc_quiet_locked(quiet, motion_mg);
    if (acc_int1_hold(false) != 0) {
        rc = -1; /* no watermark interrupt: only repo 1's stall check reads */
    }
    return rc;
}

static int hal_acc_quiet_locked(bool quiet, uint16_t motion_mg)
{
    if (quiet) {
        /* Sampling paused for the node: the callback is detached and the
         * FIFO is left in stream mode, where it overwrites its oldest
         * samples; only the motion wake on INT2 (EXTI 1) is armed. */
        hal_acc_fifo_fn cb = acc_fifo_cb;
        acc_fifo_cb = NULL;
        if (acc_ops->enable_motion_wake == NULL ||
            acc_ops->enable_motion_wake(motion_mg) != BM_OK) {
            acc_fifo_cb = cb;
            return -1;
        }
        acc_quiet_cb = cb;
        return 0;
    }
    /* The FIFO overflowed during the Stop and INT1 (watermark or overrun)
     * stays high: repo 1 reads one watermark per rising edge, so no edge
     * would come again. Restarting the FIFO (bypass empties it and drops
     * INT1, then stream mode) gives fresh edges. */
    return acc_quiet_cb != NULL ? hal_acc_start_fifo(acc_quiet_cb) : 0;
}
