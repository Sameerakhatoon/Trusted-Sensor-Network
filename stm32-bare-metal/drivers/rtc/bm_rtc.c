/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_rtc.h"

#include "bm_bkp_map.h"
#include "bm_cpu.h"
#include "bm_exti.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"

#define LSE_TIMEOUT_US  2000000UL
#define INIT_TIMEOUT_US 10000UL
#define RSF_TIMEOUT_US  50000UL

static uint32_t s_lsi_hz = 32000UL;
static bm_rtc_src_t s_src;
static uint32_t s_prediv_s = 255U;
static volatile uint32_t s_wkup_count;
static volatile uint32_t s_alarm_count;

void bm_rtc_pack(const bm_rtc_time_t *t, uint32_t *tr, uint32_t *dr)
{
    *tr = ((uint32_t)bm_bin_to_bcd(t->h) << 16) | ((uint32_t)bm_bin_to_bcd(t->m) << 8) | bm_bin_to_bcd(t->s);
    const uint8_t yy = (uint8_t)(t->year % 100U);
    *dr = ((uint32_t)bm_bin_to_bcd(yy) << 16) | ((uint32_t)(t->wday & 7U) << 13) |
          ((uint32_t)bm_bin_to_bcd(t->month) << 8) | bm_bin_to_bcd(t->day);
}

void bm_rtc_unpack(uint32_t tr, uint32_t dr, uint32_t ssr, uint32_t prediv_s, bm_rtc_time_t *t)
{
    t->h = bm_bcd_to_bin((uint8_t)((tr >> 16) & 0x3FU));
    t->m = bm_bcd_to_bin((uint8_t)((tr >> 8) & 0x7FU));
    t->s = bm_bcd_to_bin((uint8_t)(tr & 0x7FU));
    t->year = (uint16_t)(2000U + bm_bcd_to_bin((uint8_t)((dr >> 16) & 0xFFU)));
    t->wday = (uint8_t)((dr >> 13) & 7U);
    t->month = bm_bcd_to_bin((uint8_t)((dr >> 8) & 0x1FU));
    t->day = bm_bcd_to_bin((uint8_t)(dr & 0x3FU));
    /* SSR counts down from PREDIV_S: fraction = (PREDIV_S - SS) / (PREDIV_S + 1). */
    const uint32_t ss = (ssr > prediv_s) ? prediv_s : ssr;
    t->ms = (uint16_t)(((prediv_s - ss) * 1000U) / (prediv_s + 1U));
}

bool bm_rtc_reads_match(const uint32_t a[3], const uint32_t b[3])
{
    return (a[0] == b[0]) && (a[1] == b[1]) && (a[2] == b[2]);
}

uint32_t bm_rtc_prediv_s(uint32_t clk_hz)
{
    /* ck_spre = clk / ((PREDIV_A + 1) x (PREDIV_S + 1)) = 1 Hz, PREDIV_A 127. */
    const uint32_t s = (clk_hz + 64U) / 128U;
    return (s == 0U) ? 0U : (s - 1U);
}

void bm_rtc_set_lsi_hz(uint32_t lsi_hz)
{
    if ((lsi_hz >= 10000U) && (lsi_hz <= 60000U)) {
        s_lsi_hz = lsi_hz;
    }
}

bm_rtc_src_t bm_rtc_source(void)
{
    return s_src;
}

static void wp_unlock(void)
{
    BM_WR(BM_RTC->WPR, 0xCAU);
    BM_WR(BM_RTC->WPR, 0x53U);
}

static void wp_lock(void)
{
    BM_WR(BM_RTC->WPR, 0xFFU);
}

static bm_err_t enter_init(void)
{
    BM_SET(BM_RTC->ISR, BM_RTC_ISR_INIT);
    return bm_wait_reg(&BM_RTC->ISR, BM_RTC_ISR_INITF, BM_RTC_ISR_INITF, INIT_TIMEOUT_US);
}

static bm_err_t leave_init(void)
{
    BM_CLR(BM_RTC->ISR, BM_RTC_ISR_INIT);
    /* ES0182 2.9.4: wait for RSF before any later INIT entry. */
    return bm_rtc_resync();
}

bm_err_t bm_rtc_resync(void)
{
    BM_WR(BM_RTC->ISR, BM_RD(BM_RTC->ISR) & ~BM_RTC_ISR_RSF);
    return bm_wait_reg(&BM_RTC->ISR, BM_RTC_ISR_RSF, BM_RTC_ISR_RSF, RSF_TIMEOUT_US);
}

bm_err_t bm_rtc_init(bm_rtc_src_t *src_out)
{
    bm_bkp_unlock(); /* PWR clock, DBP, read-back (BM-RTC-01) */
    const uint32_t bdcr = BM_RD(BM_RCC->BDCR);
    const uint32_t sel = (bdcr & BM_RCC_BDCR_RTCSEL_Msk) >> BM_RCC_BDCR_RTCSEL_Pos;
    bm_err_t err = BM_OK;
    if (((bdcr & BM_RCC_BDCR_RTCEN) != 0U) && ((sel == BM_RCC_BDCR_RTCSEL_LSE) || (sel == BM_RCC_BDCR_RTCSEL_LSI))) {
        /* Already running from an earlier boot: keep the time. The LSI
         * must be restarted after a reset (it is not in the backup domain). */
        s_src = (sel == BM_RCC_BDCR_RTCSEL_LSE) ? BM_RTC_SRC_LSE : BM_RTC_SRC_LSI;
        if (s_src == BM_RTC_SRC_LSI) {
            BM_SET(BM_RCC->CSR, BM_RCC_CSR_LSION);
            err = bm_wait_reg(&BM_RCC->CSR, BM_RCC_CSR_LSIRDY, BM_RCC_CSR_LSIRDY, 1000U);
        }
        s_prediv_s = BM_RD(BM_RTC->PRER) & 0x7FFFU;
        if (src_out != NULL) {
            *src_out = s_src;
        }
        return err;
    }
    /* First configuration: reset the backup domain so RTCSEL can be set. */
    BM_SET(BM_RCC->BDCR, BM_RCC_BDCR_BDRST);
    BM_CLR(BM_RCC->BDCR, BM_RCC_BDCR_BDRST);
    BM_SET(BM_RCC->BDCR, BM_RCC_BDCR_LSEON);
    uint32_t clk;
    if (bm_wait_reg(&BM_RCC->BDCR, BM_RCC_BDCR_LSERDY, BM_RCC_BDCR_LSERDY, LSE_TIMEOUT_US) == BM_OK) {
        s_src = BM_RTC_SRC_LSE;
        clk = 32768U;
        BM_MOD(BM_RCC->BDCR, BM_RCC_BDCR_RTCSEL_Msk, BM_FIELD(BM_RCC_BDCR_RTCSEL_LSE, BM_RCC_BDCR_RTCSEL_Pos));
    } else {
        BM_CLR(BM_RCC->BDCR, BM_RCC_BDCR_LSEON);
        BM_SET(BM_RCC->CSR, BM_RCC_CSR_LSION);
        err = bm_wait_reg(&BM_RCC->CSR, BM_RCC_CSR_LSIRDY, BM_RCC_CSR_LSIRDY, 1000U);
        if (err != BM_OK) {
            return err;
        }
        s_src = BM_RTC_SRC_LSI;
        clk = s_lsi_hz;
        BM_MOD(BM_RCC->BDCR, BM_RCC_BDCR_RTCSEL_Msk, BM_FIELD(BM_RCC_BDCR_RTCSEL_LSI, BM_RCC_BDCR_RTCSEL_Pos));
    }
    BM_SET(BM_RCC->BDCR, BM_RCC_BDCR_RTCEN);

    /* RM0090 RTC initialisation: unlock, INIT, prescalers (synchronous
     * first, then asynchronous, as two writes), time and date, leave. */
    s_prediv_s = (s_src == BM_RTC_SRC_LSE) ? 255U : bm_rtc_prediv_s(clk);
    wp_unlock();
    err = enter_init();
    if (err == BM_OK) {
        BM_WR(BM_RTC->PRER, s_prediv_s);
        BM_WR(BM_RTC->PRER, s_prediv_s | BM_FIELD(127U, BM_RTC_PRER_PREDIV_A_Pos));
        const bm_rtc_time_t t0 = {0U, 0U, 0U, 0U, 1U, 1U, 2026U, 4U};
        uint32_t tr;
        uint32_t dr;
        bm_rtc_pack(&t0, &tr, &dr);
        BM_WR(BM_RTC->TR, tr);
        BM_WR(BM_RTC->DR, dr);
        BM_CLR(BM_RTC->CR, BM_RTC_CR_FMT); /* 24-hour */
        err = leave_init();
    }
    wp_lock();
    if (src_out != NULL) {
        *src_out = s_src;
    }
    return err;
}

bm_err_t bm_rtc_get(bm_rtc_time_t *t)
{
    if (t == NULL) {
        return BM_ERR_BADARG;
    }
    /* Read SSR and TR then DR (TR locks the shadow date until DR is read),
     * twice, and accept only matching reads (ES0182 2.9.2, BM-RTC-05). */
    uint32_t a[3];
    uint32_t b[3];
    for (uint32_t tries = 0U; tries < 4U; tries++) {
        a[2] = BM_RD(BM_RTC->SSR);
        a[0] = BM_RD(BM_RTC->TR);
        a[1] = BM_RD(BM_RTC->DR);
        b[2] = BM_RD(BM_RTC->SSR);
        b[0] = BM_RD(BM_RTC->TR);
        b[1] = BM_RD(BM_RTC->DR);
        if (bm_rtc_reads_match(a, b)) {
            bm_rtc_unpack(a[0], a[1], a[2], s_prediv_s, t);
            return BM_OK;
        }
    }
    /* The subsecond counter moved on every pair: accept the date and time
     * when only SSR differs. */
    if ((a[0] == b[0]) && (a[1] == b[1])) {
        bm_rtc_unpack(b[0], b[1], b[2], s_prediv_s, t);
        return BM_OK;
    }
    return BM_ERR_STATE;
}

bm_err_t bm_rtc_set(const bm_rtc_time_t *t)
{
    if ((t == NULL) || (t->h > 23U) || (t->m > 59U) || (t->s > 59U) || (t->month < 1U) || (t->month > 12U) ||
        (t->day < 1U) || (t->day > 31U) || (t->year < 2000U) || (t->year > 2099U)) {
        return BM_ERR_BADARG;
    }
    uint32_t tr;
    uint32_t dr;
    bm_rtc_pack(t, &tr, &dr);
    bm_bkp_unlock();
    wp_unlock();
    bm_err_t err = enter_init();
    if (err == BM_OK) {
        BM_WR(BM_RTC->TR, tr);
        BM_WR(BM_RTC->DR, dr);
        err = leave_init();
    }
    wp_lock();
    return err;
}

bm_err_t bm_rtc_wakeup_every(uint32_t seconds)
{
    if ((seconds < 1U) || (seconds > 65536U)) {
        return BM_ERR_BADARG;
    }
    bm_bkp_unlock();
    wp_unlock();
    BM_CLR(BM_RTC->CR, BM_RTC_CR_WUTE | BM_RTC_CR_WUTIE);
    bm_err_t err = bm_wait_reg(&BM_RTC->ISR, BM_RTC_ISR_WUTWF, BM_RTC_ISR_WUTWF, INIT_TIMEOUT_US);
    if (err == BM_OK) {
        BM_WR(BM_RTC->WUTR, seconds - 1U);
        BM_MOD(BM_RTC->CR, BM_RTC_CR_WUCKSEL_Msk, BM_RTC_CR_WUCKSEL_SPRE); /* ck_spre, 1 Hz */
        BM_WR(BM_RTC->ISR, BM_RD(BM_RTC->ISR) & ~BM_RTC_ISR_WUTF);
        BM_SET(BM_RTC->CR, BM_RTC_CR_WUTIE | BM_RTC_CR_WUTE);
    }
    wp_lock();
    if (err == BM_OK) {
        err = bm_exti_config_internal(BM_EXTI_LINE_RTC_WKUP, BM_EXTI_RISING);
    }
    if (err == BM_OK) {
        err = bm_nvic_enable_rtos(BM_IRQ_RTC_WKUP, BM_PRIO_RTC);
    }
    return err;
}

bm_err_t bm_rtc_wakeup_stop(void)
{
    bm_bkp_unlock();
    wp_unlock();
    BM_CLR(BM_RTC->CR, BM_RTC_CR_WUTE | BM_RTC_CR_WUTIE);
    wp_lock();
    bm_exti_mask(BM_EXTI_LINE_RTC_WKUP);
    return BM_OK;
}

uint32_t bm_rtc_wakeup_count(void)
{
    return s_wkup_count;
}

bm_err_t bm_rtc_alarm_a(uint8_t h, uint8_t m, uint8_t s)
{
    if ((h > 23U) || (m > 59U) || (s > 59U)) {
        return BM_ERR_BADARG;
    }
    bm_bkp_unlock();
    wp_unlock();
    BM_CLR(BM_RTC->CR, BM_RTC_CR_ALRAE | BM_RTC_CR_ALRAIE);
    bm_err_t err = bm_wait_reg(&BM_RTC->ISR, BM_RTC_ISR_ALRAWF, BM_RTC_ISR_ALRAWF, INIT_TIMEOUT_US);
    if (err == BM_OK) {
        /* MSK4 = 1: the date is ignored, so the alarm fires every day. */
        BM_WR(BM_RTC->ALRMAR,
              BM_BIT(31) | ((uint32_t)bm_bin_to_bcd(h) << 16) | ((uint32_t)bm_bin_to_bcd(m) << 8) | bm_bin_to_bcd(s));
        BM_SET(BM_RTC->CR, BM_RTC_CR_ALRAE | BM_RTC_CR_ALRAIE);
    }
    wp_lock();
    if (err == BM_OK) {
        err = bm_exti_config_internal(BM_EXTI_LINE_RTC_ALARM, BM_EXTI_RISING);
    }
    if (err == BM_OK) {
        err = bm_nvic_enable_rtos(BM_IRQ_RTC_Alarm, BM_PRIO_RTC);
    }
    return err;
}

uint32_t bm_rtc_alarm_count(void)
{
    return s_alarm_count;
}

void bm_rtc_wkup_isr(void)
{
    if ((BM_RD(BM_RTC->ISR) & BM_RTC_ISR_WUTF) != 0U) {
        BM_WR(BM_RTC->ISR, BM_RD(BM_RTC->ISR) & ~BM_RTC_ISR_WUTF);
        s_wkup_count++;
    }
    bm_exti_clear(BM_EXTI_LINE_RTC_WKUP);
}

void bm_rtc_alarm_isr(void)
{
    /* ES0182 2.9.3: check flag A, then B, then A again, so an alarm on the
     * shared EXTI line is not masked by the other. Only A is used here. */
    for (uint32_t pass = 0U; pass < 2U; pass++) {
        if ((BM_RD(BM_RTC->ISR) & BM_RTC_ISR_ALRAF) != 0U) {
            BM_WR(BM_RTC->ISR, BM_RD(BM_RTC->ISR) & ~BM_RTC_ISR_ALRAF);
            s_alarm_count++;
        }
    }
    bm_exti_clear(BM_EXTI_LINE_RTC_ALARM);
}

void RTC_WKUP_IRQHandler(void);
void RTC_Alarm_IRQHandler(void);

void RTC_WKUP_IRQHandler(void)
{
    bm_rtc_wkup_isr();
    bm_dsb();
}

void RTC_Alarm_IRQHandler(void)
{
    bm_rtc_alarm_isr();
    bm_dsb();
}

/* Start the requested clock and select it; BDCR must be freshly reset. A
 * missing LSE falls back to the LSI (*used says which) with BM_ERR_TIMEOUT. */
static bm_err_t start_source(bm_rtc_src_t src, bm_rtc_src_t *used)
{
    if (src == BM_RTC_SRC_LSE) {
        BM_SET(BM_RCC->BDCR, BM_RCC_BDCR_LSEON);
        if (bm_wait_reg(&BM_RCC->BDCR, BM_RCC_BDCR_LSERDY, BM_RCC_BDCR_LSERDY, LSE_TIMEOUT_US) == BM_OK) {
            BM_MOD(BM_RCC->BDCR, BM_RCC_BDCR_RTCSEL_Msk, BM_FIELD(BM_RCC_BDCR_RTCSEL_LSE, BM_RCC_BDCR_RTCSEL_Pos));
            *used = BM_RTC_SRC_LSE;
            return BM_OK;
        }
        BM_CLR(BM_RCC->BDCR, BM_RCC_BDCR_LSEON);
    }
    BM_SET(BM_RCC->CSR, BM_RCC_CSR_LSION);
    const bm_err_t err = bm_wait_reg(&BM_RCC->CSR, BM_RCC_CSR_LSIRDY, BM_RCC_CSR_LSIRDY, 1000U);
    if (err != BM_OK) {
        return err;
    }
    BM_MOD(BM_RCC->BDCR, BM_RCC_BDCR_RTCSEL_Msk, BM_FIELD(BM_RCC_BDCR_RTCSEL_LSI, BM_RCC_BDCR_RTCSEL_Pos));
    *used = BM_RTC_SRC_LSI;
    return (src == BM_RTC_SRC_LSE) ? BM_ERR_TIMEOUT : BM_OK;
}

bm_err_t bm_rtc_select(bm_rtc_src_t src)
{
    if ((src != BM_RTC_SRC_LSE) && (src != BM_RTC_SRC_LSI)) {
        return BM_ERR_BADARG;
    }
    bm_bkp_unlock();
    bm_rtc_time_t now = {0U, 0U, 0U, 0U, 1U, 1U, 2026U, 4U};
    const uint32_t bdcr = BM_RD(BM_RCC->BDCR);
    const uint32_t sel = (bdcr & BM_RCC_BDCR_RTCSEL_Msk) >> BM_RCC_BDCR_RTCSEL_Pos;
    const bool running = (bdcr & BM_RCC_BDCR_RTCEN) != 0U;
    if (running) {
        bm_ignore(bm_rtc_get(&now)); /* keep the time; the default stands if unreadable */
    }
    const uint32_t want = (src == BM_RTC_SRC_LSE) ? BM_RCC_BDCR_RTCSEL_LSE : BM_RCC_BDCR_RTCSEL_LSI;
    bm_err_t serr = BM_OK;
    bm_rtc_src_t used = src;
    if (!running || (sel != want)) {
        /* RTCSEL is write-once until a backup domain reset, which also
         * clears the backup registers: keep them across it. */
        uint32_t keep[20];
        for (uint32_t i = 0U; i < 20U; i++) {
            keep[i] = BM_RD(BM_RTC->BKP[i]);
        }
        BM_SET(BM_RCC->BDCR, BM_RCC_BDCR_BDRST);
        BM_CLR(BM_RCC->BDCR, BM_RCC_BDCR_BDRST);
        serr = start_source(src, &used);
        if ((serr != BM_OK) && (serr != BM_ERR_TIMEOUT)) {
            return serr; /* no clock at all */
        }
        BM_SET(BM_RCC->BDCR, BM_RCC_BDCR_RTCEN);
        for (uint32_t i = 0U; i < 20U; i++) {
            BM_WR(BM_RTC->BKP[i], keep[i]);
        }
    } else if (src == BM_RTC_SRC_LSI) {
        BM_SET(BM_RCC->CSR, BM_RCC_CSR_LSION); /* the LSI is not in the backup domain */
    } else {
        /* the LSE keeps running */
    }
    s_src = used;
    s_prediv_s = (s_src == BM_RTC_SRC_LSE) ? 255U : bm_rtc_prediv_s(s_lsi_hz);
    wp_unlock();
    bm_err_t err = enter_init();
    if (err == BM_OK) {
        BM_WR(BM_RTC->PRER, s_prediv_s);
        BM_WR(BM_RTC->PRER, s_prediv_s | BM_FIELD(127U, BM_RTC_PRER_PREDIV_A_Pos));
        uint32_t tr;
        uint32_t dr;
        bm_rtc_pack(&now, &tr, &dr);
        BM_WR(BM_RTC->TR, tr);
        BM_WR(BM_RTC->DR, dr);
        BM_CLR(BM_RTC->CR, BM_RTC_CR_FMT);
        err = leave_init();
    }
    wp_lock();
    return (err != BM_OK) ? err : serr;
}

bm_err_t bm_bkpsram_retention(bool on)
{
    bm_bkpsram_enable();
    if (!on) {
        BM_CLR(BM_PWR->CSR, BM_PWR_CSR_BRE);
        return BM_OK;
    }
    /* Backup regulator: keeps the backup SRAM in Standby and VBAT mode
     * (BM-RTC-07). BRR rises once the regulator is ready. */
    BM_SET(BM_PWR->CSR, BM_PWR_CSR_BRE);
    return bm_wait_reg(&BM_PWR->CSR, BM_PWR_CSR_BRR, BM_PWR_CSR_BRR, 10000U);
}

bm_err_t bm_bkpsram_init(void)
{
    return bm_bkpsram_retention(true);
}

void *bm_bkpsram_area(uint32_t area, size_t *len)
{
    typedef struct {
        uint8_t b[BM_BKPSRAM_SIZE];
    } bkp_t;
    uint8_t *base = BM_PERIPH(bkp_t, BM_BKPSRAM_BASE_ADDR)->b;
    static const uint16_t off[4] = {BM_BKPSRAM_MAILBOX_OFF, BM_BKPSRAM_CRASH_OFF, BM_BKPSRAM_LOG_OFF,
                                    BM_BKPSRAM_APP_OFF};
    static const uint16_t sz[4] = {BM_BKPSRAM_MAILBOX_LEN, BM_BKPSRAM_CRASH_LEN, BM_BKPSRAM_LOG_LEN,
                                   BM_BKPSRAM_APP_LEN};
    if (area > 3U) {
        return NULL;
    }
    if (len != NULL) {
        *len = sz[area];
    }
    return &base[off[area]];
}
