/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_sup.h"

#include <stddef.h>

#include "bm_flash.h"
#include "bm_log.h"
#include "bm_nvic.h"
#include "bm_pwr.h"
#include "bm_rtc.h"
#include "bm_sys.h"
#include "bm_tim.h"
#include "bm_wdg.h"

static const char *s_names[BM_SUP_MAX];
static uint32_t s_count;
static volatile uint32_t s_seen;
static uint32_t s_crumb;

/* BKP8R: registered checkpoints in the high half, checked-in ones in the
 * low half, as they stood at the last refused refresh. Written only when it
 * changes, so a healthy loop does not touch the backup domain. */
static void breadcrumb(uint32_t registered, uint32_t seen)
{
    const uint32_t v = ((registered & 0xFFFFUL) << 16) | (seen & 0xFFFFUL);
    if (v != s_crumb) {
        s_crumb = v;
        bm_bkp_write(BM_BKP_REG_SUP_CRUMB, v);
    }
}

void bm_sup_breadcrumb(uint32_t *registered, uint32_t *checked_in)
{
    const uint32_t v = bm_bkp_read(BM_BKP_REG_SUP_CRUMB);
    if (registered != NULL) {
        *registered = v >> 16;
    }
    if (checked_in != NULL) {
        *checked_in = v & 0xFFFFUL;
    }
}

int bm_sup_register(const char *name)
{
    if (s_count >= (uint32_t)BM_SUP_MAX) {
        return -1;
    }
    s_names[s_count] = name;
    s_count++;
    return (int)(s_count - 1U);
}

void bm_sup_checkin(int id)
{
    if ((id >= 0) && ((uint32_t)id < s_count)) {
        const uint32_t prev = bm_crit_enter();
        s_seen |= 1UL << (uint32_t)id;
        bm_crit_exit(prev);
    }
}

uint32_t bm_sup_missing(void)
{
    const uint32_t all = (s_count == 32U) ? 0xFFFFFFFFUL : ((1UL << s_count) - 1U);
    return all & ~s_seen;
}

bool bm_sup_poll(void)
{
    if (s_count == 0U) {
        return false;
    }
    if (bm_sup_missing() != 0U) {
        const uint32_t all = (s_count == 32U) ? 0xFFFFFFFFUL : ((1UL << s_count) - 1U);
        breadcrumb(all, s_seen & all);
        return false;
    }
    const uint32_t prev = bm_crit_enter();
    s_seen = 0U;
    bm_crit_exit(prev);
    bm_iwdg_refresh();
    return true;
}

const char *bm_sup_name(int id)
{
    return ((id >= 0) && ((uint32_t)id < s_count)) ? s_names[id] : NULL;
}

void bm_sup_reset(void)
{
    s_count = 0U;
    s_seen = 0U;
}

bm_err_t bm_sup_lsi_calibrate(uint32_t *lsi_hz)
{
    uint32_t hz = 0U;
    bm_err_t err = bm_lsi_measure(&hz);
    if ((err == BM_OK) && ((hz < BM_SUP_LSI_MIN_HZ) || (hz > BM_SUP_LSI_MAX_HZ))) {
        err = BM_ERR_RANGE;
    }
    if (err == BM_OK) {
        bm_iwdg_set_lsi_hz(hz);
        bm_rtc_set_lsi_hz(hz);
    } else {
        hz = 0U;
    }
    if (lsi_hz != NULL) {
        *lsi_hz = hz;
    }
    return err;
}

static volatile bool s_pvd_seen;

static void pvd_cb(void *ctx)
{
    (void)ctx;
    if (bm_pwr_pvd_low()) {
        s_pvd_seen = true;
        bm_flash_set_inhibit(true);
        bm_log_flush();
    }
}

bm_err_t bm_sup_pvd_enable(void)
{
    return bm_pwr_pvd_enable(BM_PWR_PLS_FW, pvd_cb, NULL);
}

bool bm_sup_pvd_seen(void)
{
    return s_pvd_seen;
}
