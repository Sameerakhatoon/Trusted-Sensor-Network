/*
 * supervise.c - health policy, task watchdog, monitors and power policy.
 * See supervise.h; the numbers come from spec sections 6.21, 6.22, 6.24 and
 * 6.30 and the IWDG and LSI figures from DS8626 (LSI 17 to 47 kHz).
 */
#include "supervise.h"

#include <string.h>

static bool after(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

/* ---- health (FW-HLT-02): hard failures fail at once, soft ones wait ---- */

health_verdict_t health_eval(const health_snapshot_t *s, uint32_t *why)
{
    uint32_t hard = 0u, soft = 0u;
    if (s->fault_since_boot) {
        hard |= HLT_FAULT;
    }
    if (s->busoff_count != 0u) {
        hard |= HLT_BUSOFF;
    }
    if (s->min_stack_margin_pct < 10u) {
        hard |= HLT_STACK;
    }
    if (s->sensors_present != s->sensors_expected) {
        hard |= HLT_SENSORS;
    }
    if (s->good_windows < 3u) {
        soft |= HLT_CHECKIN;
    }
    if (!s->heartbeat_seen) {
        soft |= HLT_HEARTBEAT;
    }
    if (s->ms_since_last_miss < 30000u) {
        soft |= HLT_DEADLINE;
    }
    if (hard != 0u) {
        *why = hard | soft;
        return HEALTH_FAIL;
    }
    if (soft == 0u) {
        *why = 0u;
        return HEALTH_PASS;
    }
    if (s->elapsed_ms >= HEALTH_WINDOW_MS) {
        *why = soft | HLT_TIMEOUT;
        return HEALTH_FAIL;
    }
    *why = soft;
    return HEALTH_PENDING;
}

/* ---- task watchdog -------------------------------------------------------- */

void wdg_init(wdg_sup_t *w, uint8_t n, uint32_t now)
{
    memset(w, 0, sizeof *w);
    w->n = n < WDG_MAX_TASKS ? n : WDG_MAX_TASKS;
    for (uint8_t i = 0; i < w->n; i++) {
        w->t[i].last_checkin = now;
    }
}

void wdg_configure(wdg_sup_t *w, uint8_t id, uint32_t window_ms, bool exempt_idle)
{
    if (id < w->n) {
        w->t[id].window_ms = window_ms;
        w->t[id].exempt_idle = exempt_idle;
    }
}

void wdg_checkin(wdg_sup_t *w, uint8_t id, uint32_t now)
{
    if (id < w->n) {
        w->t[id].last_checkin = now;
    }
}

void wdg_set_idle(wdg_sup_t *w, uint8_t id, bool idle, uint32_t now)
{
    if (id < w->n) {
        w->t[id].idle = idle;
        w->t[id].last_checkin = now; /* leaving idle starts a fresh window */
    }
}

void wdg_maintenance(wdg_sup_t *w, uint32_t until, uint32_t now)
{
    w->maint = true;
    w->maint_until = until;
    for (uint8_t i = 0; i < w->n; i++) {
        w->t[i].last_checkin = now;
    }
}

bool wdg_evaluate(wdg_sup_t *w, uint32_t now, bool trial_deadline_passed)
{
    if (w->starved) {
        return false;
    }
    if (w->maint) {
        if (!after(now, w->maint_until)) {
            return true; /* FW-UPD-12: stalls during erase are declared, not failures */
        }
        w->maint = false;
        for (uint8_t i = 0; i < w->n; i++) {
            w->t[i].last_checkin = now;
        }
    }
    for (uint8_t i = 0; i < w->n; i++) {
        const wdg_task_t *t = &w->t[i];
        if (t->window_ms == 0u || (t->exempt_idle && t->idle)) {
            continue;
        }
        if (after(now, t->last_checkin + t->window_ms)) {
            w->starved = true;
            w->good_windows = 0;
            w->crumb.task = i;
            w->crumb.last_checkin = t->last_checkin;
            w->crumb.now = now;
            return false; /* FW-WDG-03: breadcrumb, then let the IWDG fire */
        }
    }
    if (w->good_windows < 255u) {
        w->good_windows++;
    }
    return !trial_deadline_passed; /* the trial deadline also withholds the kick */
}

uint32_t iwdg_timeout_ms(uint32_t prescaler, uint32_t reload, uint32_t lsi_hz)
{
    return (uint32_t)(((uint64_t)prescaler * (reload + 1u) * 1000u) / lsi_hz);
}

/* ---- monitors (TA-REL-02, TA-REL-03, TA-REL-06) ---------------------------- */

void mon_job_start(mon_task_t *m)
{
    m->job_cycles = 0;
    m->overrun_this_job = false;
}

bool mon_switched_out(mon_task_t *m, uint32_t ran_cycles)
{
    m->job_cycles += ran_cycles;
    if (!m->overrun_this_job && m->budget_cycles != 0u && m->job_cycles > m->budget_cycles) {
        m->overrun_this_job = true; /* logged once per job */
        m->overruns++;
        return true;
    }
    return false;
}

mon_result_t mon_job_end(mon_task_t *m, uint32_t release_ms, uint32_t deadline_ms, uint32_t now_ms)
{
    m->jobs++;
    if (m->job_cycles > m->max_job_cycles) {
        m->max_job_cycles = m->job_cycles;
    }
    uint32_t resp = now_ms - release_ms;
    if (resp > m->max_resp_ms) {
        m->max_resp_ms = resp;
    }
    if (resp > deadline_ms) {
        m->misses++;
        if (++m->consecutive_misses >= 3u) {
            return MON_ESCALATE;
        }
        return MON_MISS;
    }
    m->consecutive_misses = 0;
    return MON_OK;
}

/* ---- power policy (FW-PWR-01, 02, 04, FW-WDG-06) --------------------------- */

pwr_plan_t pwr_decide(uint32_t idle_ms, uint32_t vetoes, uint32_t threshold_ms,
                      uint32_t iwdg_min_ms)
{
    pwr_plan_t p = {PWR_NONE, 0u};
    if (idle_ms == 0u) {
        return p;
    }
    uint32_t cap = iwdg_min_ms / 2u; /* never sleep through half an IWDG period */
    if (cap > PWR_RTC_MAX_MS) {
        cap = PWR_RTC_MAX_MS;
    }
    p.ms = idle_ms < cap ? idle_ms : cap;
    p.mode = (vetoes == 0u && p.ms >= threshold_ms) ? PWR_STOP : PWR_SLEEP;
    return p;
}

uint32_t pwr_battery_hours(uint32_t capacity_mah, uint32_t run_ua, uint32_t sleep_ua,
                           uint32_t stop_ua, uint32_t run_pm, uint32_t sleep_pm, uint32_t stop_pm)
{
    uint64_t avg_ua_x1000 =
        (uint64_t)run_ua * run_pm + (uint64_t)sleep_ua * sleep_pm + (uint64_t)stop_ua * stop_pm;
    if (avg_ua_x1000 == 0u) {
        return UINT32_MAX;
    }
    /* hours = mAh * 1000 uA/mA / avg_uA */
    return (uint32_t)(((uint64_t)capacity_mah * 1000u * 1000u) / avg_ua_x1000);
}
