/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RTC, backup registers and backup SRAM (section 6.22, RM0090 RTC and PWR).
 *
 * Clock source: LSE when a crystal is fitted and starts within 2 s,
 * otherwise LSI with the prescaler set from the measured LSI frequency. The
 * Discovery board ships without the 32.768 kHz crystal (UM1472), so LSI is
 * the normal case and the accuracy is reported, not assumed. HSE through
 * RTCPRE is never used: it stops in Stop and Standby.
 *
 * Errata (ES0182): 2.2.17 DBP needs a read-back before the first backup
 * write (bm_bkp_unlock); 2.9.2 the calendar can be read inconsistently, so
 * two consecutive reads must match; 2.9.4 after leaving INIT, wait for RSF
 * before entering INIT again.
 *
 * On the Discovery VBAT is tied to VDD: backup data survives resets and
 * Standby, not a power cycle, unless a coin cell is added.
 */
#ifndef BM_RTC_H
#define BM_RTC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

typedef enum { BM_RTC_SRC_NONE = 0, BM_RTC_SRC_LSE = 1, BM_RTC_SRC_LSI = 2 } bm_rtc_src_t;

typedef struct {
    uint8_t h, m, s;
    uint16_t ms;
    uint8_t day, month;
    uint16_t year;
    uint8_t wday; /* 1 = Monday ... 7 = Sunday */
} bm_rtc_time_t;

/* Pure (UT-RTC-01). */
static inline uint8_t bm_bcd_to_bin(uint8_t bcd)
{
    return (uint8_t)(((bcd >> 4) * 10U) + (bcd & 0x0FU));
}
static inline uint8_t bm_bin_to_bcd(uint8_t bin)
{
    return (uint8_t)(((bin / 10U) << 4) | (bin % 10U));
}
/* Pack time and date into TR and DR values (24-hour format). */
void bm_rtc_pack(const bm_rtc_time_t *t, uint32_t *tr, uint32_t *dr);
/* Unpack TR, DR and SSR (with PREDIV_S for the milliseconds). */
void bm_rtc_unpack(uint32_t tr, uint32_t dr, uint32_t ssr, uint32_t prediv_s, bm_rtc_time_t *t);
/* Double-read acceptance (ES0182 2.9.2): true when two reads match. */
bool bm_rtc_reads_match(const uint32_t a[3], const uint32_t b[3]);
/* Synchronous prescaler for a 1 Hz calendar with PREDIV_A = 127. */
uint32_t bm_rtc_prediv_s(uint32_t clk_hz);

/* Use the measured LSI frequency for the prescaler (BM-RTC-02). */
void bm_rtc_set_lsi_hz(uint32_t lsi_hz);
bm_err_t bm_rtc_init(bm_rtc_src_t *src_out) BM_MUST_CHECK;
bm_err_t bm_rtc_get(bm_rtc_time_t *t) BM_MUST_CHECK;
bm_err_t bm_rtc_set(const bm_rtc_time_t *t) BM_MUST_CHECK;
/* After waking from Stop or Standby: clear RSF and wait for it (BM-RTC-04). */
bm_err_t bm_rtc_resync(void) BM_MUST_CHECK;
/* Wake-up timer, 1 s to 65536 s, on EXTI line 22 (BM-RTC-06). */
bm_err_t bm_rtc_wakeup_every(uint32_t seconds) BM_MUST_CHECK;
bm_err_t bm_rtc_wakeup_stop(void);
uint32_t bm_rtc_wakeup_count(void);
/* Alarm A at hh:mm:ss every day, on EXTI line 17. */
bm_err_t bm_rtc_alarm_a(uint8_t h, uint8_t m, uint8_t s) BM_MUST_CHECK;
uint32_t bm_rtc_alarm_count(void);
bm_rtc_src_t bm_rtc_source(void);
/* Run the calendar from a chosen source (HIL-RTC-02): LSE (BM_ERR_TIMEOUT if
 * it does not start within 2 s; the RTC then runs from the LSI) or LSI with
 * PREDIV_S from bm_rtc_set_lsi_hz(). The same source only rewrites the
 * prescalers; another source needs a backup domain reset (RM0090 RCC_BDCR
 * RTCSEL), around which the 20 backup registers and the time are kept. */
bm_err_t bm_rtc_select(bm_rtc_src_t src) BM_MUST_CHECK;

/* Backup SRAM with retention in Standby and VBAT (PWR_CSR BRE, BRR).
 * Returns a pointer to an area of the shared map (bm_bkp_map.h). */
bm_err_t bm_bkpsram_init(void) BM_MUST_CHECK;
/* Backup regulator on (wait for BRR) or off, so the backup SRAM is kept or
 * lost in Standby (BM-RTC-07, HIL-RTC-03). */
bm_err_t bm_bkpsram_retention(bool on) BM_MUST_CHECK;
void *bm_bkpsram_area(uint32_t area, size_t *len);

void bm_rtc_wkup_isr(void);
void bm_rtc_alarm_isr(void);

#endif /* BM_RTC_H */
