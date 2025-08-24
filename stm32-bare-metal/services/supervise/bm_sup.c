/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_sup.h"

#include <stddef.h>

#include "bm_nvic.h"
#include "bm_wdg.h"

static const char *s_names[BM_SUP_MAX];
static uint32_t s_count;
static volatile uint32_t s_seen;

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
    if ((s_count == 0U) || (bm_sup_missing() != 0U)) {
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
