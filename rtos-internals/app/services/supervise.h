/*
 * supervise.h - pure decision logic for supervision, health and power:
 *   health_eval    the image-confirmation policy (6.21, FW-HLT-02, FW-HLT-05)
 *   wdg_*          task check-ins in front of the IWDG (6.22)
 *   mon_*          overrun and deadline-miss monitors (6.30, TA-REL-02/03/06)
 *   pwr_decide     tickless Stop or Sleep, vetoes and caps (6.24)
 *   iwdg_*         IWDG timeout arithmetic over the LSI range (FW-WDG-04)
 * No kernel calls and no registers: all of it is tested on the host.
 */
#ifndef SUPERVISE_H
#define SUPERVISE_H

#include <stdbool.h>
#include <stdint.h>

/* ---- health ------------------------------------------------------------- */
enum {
    HLT_CHECKIN = 1u << 0,   /* fewer than 3 consecutive good supervisor windows */
    HLT_HEARTBEAT = 1u << 1, /* no GW_HEARTBEAT yet */
    HLT_BUSOFF = 1u << 2,    /* bus-off since boot */
    HLT_SENSORS = 1u << 3,   /* sensor presence differs from the confirmed image */
    HLT_STACK = 1u << 4,     /* a stack margin below 10 percent */
    HLT_FAULT = 1u << 5,     /* a crash record created since boot */
    HLT_DEADLINE = 1u << 6,  /* a deadline miss in the last 30 s */
    HLT_TIMEOUT = 1u << 7    /* 120 s passed without a pass */
};
typedef enum { HEALTH_PENDING = 0, HEALTH_PASS, HEALTH_FAIL } health_verdict_t;

typedef struct {
    uint32_t elapsed_ms;  /* since boot */
    uint8_t good_windows; /* consecutive supervisor windows with all check-ins */
    bool heartbeat_seen;
    uint32_t busoff_count;
    uint8_t sensors_present;  /* bit 0 accelerometer, bit 1 BME280 */
    uint8_t sensors_expected; /* as reported by the previously confirmed image */
    uint8_t min_stack_margin_pct;
    bool fault_since_boot;
    uint32_t ms_since_last_miss; /* UINT32_MAX if none */
} health_snapshot_t;

#define HEALTH_WINDOW_MS 120000u
health_verdict_t health_eval(const health_snapshot_t *s, uint32_t *why);

/* ---- task watchdog ---------------------------------------------------- */
#define WDG_MAX_TASKS 12u
typedef struct {
    uint32_t window_ms; /* 0: not monitored */
    bool exempt_idle;   /* sporadic: exempt while blocked on an empty queue */
    bool idle;
    uint32_t last_checkin;
} wdg_task_t;

typedef struct {
    uint8_t task;
    uint8_t state;
    uint32_t last_checkin;
    uint32_t now;
    uint32_t saved_pc;
} wdg_breadcrumb_t;

typedef struct {
    wdg_task_t t[WDG_MAX_TASKS];
    uint8_t n;
    uint32_t maint_until; /* maintenance window end (erase), 0 if none */
    bool maint;
    bool starved; /* latched: never kick again */
    wdg_breadcrumb_t crumb;
    uint8_t good_windows;
} wdg_sup_t;

void wdg_init(wdg_sup_t *w, uint8_t n, uint32_t now);
void wdg_configure(wdg_sup_t *w, uint8_t id, uint32_t window_ms, bool exempt_idle);
void wdg_checkin(wdg_sup_t *w, uint8_t id, uint32_t now);
void wdg_set_idle(wdg_sup_t *w, uint8_t id, bool idle, uint32_t now);
void wdg_maintenance(wdg_sup_t *w, uint32_t until, uint32_t now);
/* Every supervisor period. Returns true when the IWDG may be kicked. On the
 * first starved task it fills the breadcrumb and latches (FW-WDG-03). */
bool wdg_evaluate(wdg_sup_t *w, uint32_t now, bool trial_deadline_passed);

/* IWDG timeout in ms for a prescaler, reload and LSI frequency. */
uint32_t iwdg_timeout_ms(uint32_t prescaler, uint32_t reload, uint32_t lsi_hz);

/* ---- overrun and deadline monitors ---------------------------------- */
typedef enum { MON_OK = 0, MON_MISS, MON_ESCALATE } mon_result_t;
typedef struct {
    uint32_t budget_cycles;
    uint32_t job_cycles;
    bool overrun_this_job;
    uint32_t overruns, misses, jobs;
    uint8_t consecutive_misses;
    uint32_t max_job_cycles, max_resp_ms;
    uint32_t inject_cycles; /* TA-REL-01 fault injection */
} mon_task_t;

void mon_job_start(mon_task_t *m);
/* At switch-out: add the slice; true when this job just went over budget. */
bool mon_switched_out(mon_task_t *m, uint32_t ran_cycles);
mon_result_t mon_job_end(mon_task_t *m, uint32_t release_ms, uint32_t deadline_ms, uint32_t now_ms);

/* ---- power policy -------------------------------------------------------- */
enum {
    PWR_VETO_UDS = 1u << 0,   /* non-default session */
    PWR_VETO_ISOTP = 1u << 1, /* transfer in progress */
    PWR_VETO_DMA = 1u << 2,
    PWR_VETO_CANTX = 1u << 3,
    PWR_VETO_UART = 1u << 4
};
typedef enum { PWR_NONE = 0, PWR_SLEEP, PWR_STOP } pwr_mode_t;
typedef struct {
    pwr_mode_t mode;
    uint32_t ms;
} pwr_plan_t;

#define PWR_RTC_MAX_MS 32000u /* RTC wakeup counter at RTCCLK/2: 65536 / 2048 Hz */
pwr_plan_t pwr_decide(uint32_t idle_ms, uint32_t vetoes, uint32_t threshold_ms,
                      uint32_t iwdg_min_ms);
/* FW-PWR-08: battery life in hours for residencies in per mille. */
uint32_t pwr_battery_hours(uint32_t capacity_mah, uint32_t run_ua, uint32_t sleep_ua,
                           uint32_t stop_ua, uint32_t run_pm, uint32_t sleep_pm, uint32_t stop_pm);

#endif
