/*
 * tasks.c - the product tasks on FreeRTOS (spec 6.14 to 6.24). Priorities,
 * periods, budgets, stacks and trace IDs come from task_config.h, generated
 * from taskset.yaml. Every object is static, in CCM except DMA-reachable
 * buffers (ADR-007, spec 6.13 memory placement).
 *
 * The update agent runs inside uds_server: a download step is synchronous
 * with its request, so a separate task added only a hand-off (the task set
 * charges the programming time to uds_server in download mode).
 */
#include <string.h>

#include "FreeRTOS.h"
#include "bm_assert.h"
#include "bm_crash.h"
#include "bm_diag.h"
#include "bm_uart.h"
#include "boot_dids.h"
#include "boot_share.h"
#include "can_frames.h"
#include "crash_ext.h"
#include "crc32.h"
#include "events.h"
#include "isotp.h"
#include "node.h"
#include "node_hal.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "uds.h"
#include "upd.h"
#include "upd_uds.h"

#define CCM __attribute__((section(".ccm_bss")))

node_t g_node;
evlog_ring_t g_log __attribute__((section(".noinit")));
wdg_sup_t g_wdg;
mon_task_t g_mon[TASKSET_COUNT];

extern const upd_flash_if_t g_flash_if;
extern const upd_boot_if_t g_boot_if;
extern const upd_verify_if_t g_verify_if;
int boot_glue_confirm(void);
void node_log_flush_for_reset(void);

/* The monitor budget of one uds_server job: TransferData programs and reads
 * back up to 2 KB, and RequestTransferExit finishes the hash, under the
 * download budget (taskset.yaml download_c_us); every other request under
 * the ordinary one. Erase and the image check answer 0x78 and run as
 * declared long operations, outside the budget. */
static uint32_t uds_job_budget_us(const uint8_t *q, uint32_t n)
{
    if (n >= 1u && (q[0] == 0x36u || q[0] == 0x37u)) { /* the transfer and its exit hash */
        return TASK_UDS_SERVER_DOWNLOAD_BUDGET_US;
    }
    return TASK_UDS_SERVER_BUDGET_US;
}
int boot_glue_did_fd00(uint8_t out[32]);
int boot_glue_did_fd02(uint32_t isotp_overruns, uint32_t busoff, uint8_t *out, uint16_t cap);
static const uint8_t *crash_ext_bytes(void);

/* ---- task table ------------------------------------------------------------ */

typedef struct {
    StaticTask_t tcb;
    TaskHandle_t h;
} task_slot_t;
static task_slot_t slots[TASKSET_COUNT] CCM;

#define STACK(name, words) static StackType_t name##_stack[words] CCM
STACK(supervisor, TASK_SUPERVISOR_STACK_WORDS);
STACK(isotp_rx, TASK_ISOTP_RX_STACK_WORDS);
STACK(acc_task, TASK_ACC_TASK_STACK_WORDS);
STACK(can_tx, TASK_CAN_TX_STACK_WORDS);
STACK(uds_server, TASK_UDS_SERVER_STACK_WORDS);
STACK(env_task, TASK_ENV_TASK_STACK_WORDS);
STACK(health_task, TASK_HEALTH_TASK_STACK_WORDS);
STACK(logger_task, TASK_LOGGER_TASK_STACK_WORDS);

uint32_t node_ms(void) { return (uint32_t)(xTaskGetTickCount() * (1000u / configTICK_RATE_HZ)); }

void node_log(uint16_t id, uint8_t level, uint32_t a0, uint32_t a1)
{
    evlog_put(&g_log, id, level, node_current_trace(), a0, a1);
}

static void checkin(task_id_t id) { wdg_checkin(&g_wdg, (uint8_t)id, node_ms()); }

/* Job bracket for the deadline monitor (TA-REL-03, TA-REL-06). */
void trace_account_running(void);

static void job_end(task_id_t id, TickType_t release, uint32_t d_ms)
{
    trace_account_running();
    uint32_t now = node_ms();
    mon_result_t r = mon_job_end(&g_mon[id], (uint32_t)release, d_ms, now);
    if (r != MON_OK) {
        node_log(EV_DEADLINE_MISS, EVL_ERROR, id, now - (uint32_t)release);
    }
    if (r == MON_ESCALATE) {
        node_fatal(FAULT_CLASS_DEADLINE_ESCALATION, id);
    }
    mon_job_start(&g_mon[id]);
}

/* TA-REL-01 fault injection: extra busy time per job, or no check-ins. */
static volatile uint32_t inject_us[TASKSET_COUNT];
static volatile uint8_t inject_starve = 0xFF;

static void injected_work(task_id_t id)
{
    uint32_t us = inject_us[id];
    if (us != 0u) {
        uint32_t t0 = hal_cycles32();
        while (hal_cycles32() - t0 < us * (configCPU_CLOCK_HZ / 1000000u)) {
        }
    }
}

static int inject(uint8_t op, uint8_t task, uint32_t arg)
{
#ifdef NODE_DEBUG
    if (task >= TASKSET_COUNT) {
        return -1;
    }
    if (op == 1u) {
        inject_us[task] = arg;
    } else if (op == 2u) {
        inject_starve = task;
    } else if (op == 3u) {
        memset((void *)inject_us, 0, sizeof inject_us);
        inject_starve = 0xFF;
    } else if (op == 4u) {
        node_log(EV_INJECT, EVL_WARN, op, task);
        __asm volatile("udf #0"); /* T-RENODE-05 / T-FI-06: a fault in task context */
    } else if (op == 5u) {
        node_log(EV_INJECT, EVL_WARN, op, task);
        BM_ASSERT(arg == 0xA55E7u); /* T-RENODE-05: a failed assert in task context */
    } else {
        return -1;
    }
    node_log(EV_INJECT, EVL_WARN, op, task);
    return 0;
#else
    (void)op;
    (void)task;
    (void)arg;
    return -1; /* release builds: RID 0xF0F0 does not exist */
#endif
}

/* ---- CAN transmit path ----------------------------------------------------- */

static uint32_t tx_dropped;

static void can_out(const can_frame_t *f)
{
    if (hal_can_send(f) != 0) {
        tx_dropped++; /* repo 1's ordered queue is full: count, never reorder */
    }
}

/* ---- ISO-TP and UDS -------------------------------------------------------- */

#define EV_RESPONSE 0xFFFFu
static StaticQueue_t rxq_s CCM;
static can_frame_t rxq_buf[24];
static QueueHandle_t rxq;
static isotp_link_t link;
static uint8_t uds_req[ISOTP_BUF_SIZE], uds_rsp[ISOTP_BUF_SIZE];
static uint16_t uds_req_len, uds_rsp_len;
static bool uds_req_functional;
static uds_server_t uds;
static upd_ctx_t upd;
static upd_uds_t upd_binding;
static quiet_t g_quiet;

/* ---- quiet mode (FW-PWR-05, RID 0xFF02) -------------------------------------
 * Runs in uds_server after the routine's positive response is on the bus.
 * Sampling pauses (the accelerometer FIFO off, its motion wake on INT2), a
 * last NODE_STATUS says QUIET, the log is flushed, and the scheduler is
 * suspended while the core sleeps in Stop chunks of at most 2 s, kicking the
 * IWDG between them (it runs in Stop on the F407), until a CAN frame (lost:
 * it only wakes the core), motion, console input or the timeout. Kernel time
 * pauses meanwhile, so no task sees missed periods or deadlines; the RTC
 * keeps wall time. On the wake: the RTC is resynchronised (in the HAL),
 * sampling resumes at 400 Hz and NODE_STATUS goes out at once. */
#define QUIET_MOTION_MG 200u

static void node_quiet(uint16_t timeout_s)
{
    node_log(EV_QUIET_ENTER, EVL_INFO, timeout_s, 0);
    uint8_t before = g_node.state;
    (void)hal_acc_quiet(true, QUIET_MOTION_MG);
    g_node.state = NODE_STATE_QUIET;
    g_node.status_now = true; /* can_tx sends NODE_STATUS QUIET at its next 10 ms step */
    for (int i = 0; i < 50 && (g_node.status_now || hal_can_tx_pending()); i++) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    node_log_flush_for_reset(); /* the console is quiet before Stop */
    vTaskSuspendAll();
    uint32_t slept = 0, by = 0;
    quiet_wake_t why = QUIET_WAKE_TIMEOUT;
    for (;;) {
        uint32_t chunk = quiet_next_chunk(timeout_s, slept);
        if (chunk == 0u) {
            break;
        }
        uint32_t s = hal_stop_sleep_ex(chunk, HAL_WAKE_CAN | HAL_WAKE_MOTION | HAL_WAKE_UART, &by);
        hal_iwdg_kick();
        slept += s;
        quiet_wake_t w = quiet_wake_reason(by);
        if (w != QUIET_WAKE_NONE) {
            why = w;
            break;
        }
        if (s == 0u) {
            why = QUIET_WAKE_ERROR; /* no RTC, or Stop refused: do not spin */
            break;
        }
    }
    (void)xTaskResumeAll();
    quiet_done(&g_quiet, why, slept);
    (void)hal_acc_quiet(false, 0);
    g_node.state = before;
    g_node.status_now = true;
    node_log(EV_QUIET_WAKE, EVL_INFO, (uint32_t)why, slept);
}

static void isotp_send_frame(void *ctx, uint16_t id, const uint8_t d[8])
{
    (void)ctx;
    can_frame_t f = {.id = id, .dlc = 8};
    memcpy(f.data, d, 8);
    can_out(&f);
}

static void can_rx_isr(const can_frame_t *f, bool *woken)
{
    BaseType_t w = pdFALSE;
    (void)xQueueSendFromISR(rxq, f, &w); /* FW-ISOTP-06: the ISR only queues */
    *woken = *woken || w == pdTRUE;
}

/* Repo 1's CAN RX hook, in the RX interrupt (level 6): wake isotp_rx. The
 * hook may fire with no new frame (FOVR or FULL only); a give on a
 * notification that is taken with clear-on-exit is idempotent. */
static void can_wake_isr(void)
{
    TaskHandle_t h = slots[TASK_ISOTP_RX].h;
    if (h == NULL) {
        return; /* before the task exists the ring simply waits */
    }
    BaseType_t w = pdFALSE;
    vTaskNotifyGiveFromISR(h, &w);
    portYIELD_FROM_ISR(w);
}

/* The longest isotp_rx blocks with nothing to time: well inside its 1 s
 * watchdog window, and long enough to let the node reach Stop when idle. */
#define ISOTP_IDLE_WAIT_MS 500u

static void isotp_rx_task(void *arg)
{
    (void)arg;
    uint16_t phys = (uint16_t)(UDS_ID_PHYS_REQ_BASE + g_node.node - 1u);
    for (;;) {
        uint32_t due = isotp_next_due(&link, node_ms());
        bool idle = due == UINT32_MAX;
        wdg_set_idle(&g_wdg, TASK_ISOTP_RX, idle, node_ms());
        /* Block until repo 1's RX hook, a response from uds_server or the
         * next ISO-TP timer (FW-ISOTP-06); no more polling of the ring. */
        uint32_t wait = due < ISOTP_IDLE_WAIT_MS ? due : ISOTP_IDLE_WAIT_MS;
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait));
        (void)hal_can_drain();
        can_frame_t f;
        while (xQueueReceive(rxq, &f, 0) == pdTRUE) {
            if (f.id == CAN_ID_GW_HEARTBEAT) {
                gw_heartbeat_t hb;
                if (can_unpack_gw_heartbeat(&f, &hb)) {
                    g_node.heartbeat_seen = true;
                }
            } else if (f.id == EV_RESPONSE) {
                (void)isotp_send(&link, uds_rsp, uds_rsp_len, node_ms());
            } else if (f.id == phys || f.id == UDS_ID_FUNCTIONAL) {
                isotp_event_t ev = isotp_on_frame(&link, f.data, f.dlc, node_ms());
                if (ev == ISOTP_EV_RX_DONE) {
                    memcpy(uds_req, link.rx_buf, link.rx_len);
                    uds_req_len = link.rx_len;
                    uds_req_functional = f.id == UDS_ID_FUNCTIONAL;
                    xTaskNotifyGive(slots[TASK_UDS_SERVER].h);
                } else if (ev == ISOTP_EV_RX_ABORT) {
                    node_log(EV_ISOTP_ABORT, EVL_WARN, ev, 0);
                }
            }
        }
        isotp_event_t ev = isotp_poll(&link, node_ms());
        if (ev == ISOTP_EV_RX_ABORT || ev == ISOTP_EV_TX_ABORT) {
            node_log(EV_ISOTP_ABORT, EVL_WARN, ev, 0);
        }
        g_node.uds_vetoes = (g_node.uds_vetoes & ~(uint32_t)PWR_VETO_ISOTP) |
                            (isotp_rx_busy(&link) || isotp_tx_busy(&link) ? PWR_VETO_ISOTP : 0u);
        checkin(TASK_ISOTP_RX);
    }
}

static void respond(int len)
{
    if (len <= 0) {
        return;
    }
    uds_rsp_len = (uint16_t)len;
    can_frame_t marker = {.id = EV_RESPONSE};
    (void)xQueueSend(rxq, &marker, portMAX_DELAY);
    xTaskNotifyGive(slots[TASK_ISOTP_RX].h); /* isotp_rx blocks on its notification */
    while (isotp_tx_busy(&link) || uxQueueMessagesWaiting(rxq) > 0u) {
        vTaskDelay(1); /* the response must be on the bus before the next step */
    }
}

static int did_read(void *ctx, uint16_t did, uint8_t *out, uint16_t cap);

static void on_upd_state(upd_state_t s)
{
    if (s == UPD_ERASING) {
        g_node.state = NODE_STATE_UPDATE_ERASE;
        /* 3 sectors x 2 s worst case at x32 plus margin (FW-UPD-12) */
        wdg_maintenance(&g_wdg, node_ms() + 8000u, node_ms());
    } else if (s == UPD_RECEIVING) {
        g_node.state = NODE_STATE_UPDATE_RX;
        node_log(EV_DOWNLOAD_START, EVL_INFO, upd.slot, upd.announced);
    } else if (s == UPD_RECEIVED) {
        node_log(EV_DOWNLOAD_END, EVL_INFO, upd.blocks, upd.repeats);
    } else if (s == UPD_READY) {
        g_node.state = NODE_STATE_UPDATE_READY;
    } else if (s == UPD_IDLE) {
        g_node.state = g_node.trial && !g_node.confirmed ? NODE_STATE_TRIAL : NODE_STATE_RUNNING;
    }
}

static void uds_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t got = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
        uds_tick(&uds, node_ms());
        g_node.uds_vetoes = (g_node.uds_vetoes & ~(uint32_t)PWR_VETO_UDS) |
                            (uds.session != UDS_SESSION_DEFAULT ? PWR_VETO_UDS : 0u);
        if (got != 0u) {
            TickType_t release = xTaskGetTickCount();
            /* the budget of this job, chosen before it runs: the monitor
             * compares the running count against it during the job */
            g_mon[TASK_UDS_SERVER].budget_cycles =
                uds_job_budget_us(uds_req, uds_req_len) * (configCPU_CLOCK_HZ / 1000000u);
            int len = uds_handle(&uds, uds_req, uds_req_len, uds_req_functional, uds_rsp,
                                 sizeof uds_rsp, node_ms());
            respond(len);
            bool done = uds.pending_sid == 0u;
            bool long_op = !done; /* erase, check: a declared maintenance window, not a job */
            if (long_op) {
                g_mon[TASK_UDS_SERVER].budget_cycles = 0; /* no budget once 0x78 is out */
            }
            while (!done) { /* NRC 0x78 before each long step (FW-UDS-06) */
                checkin(TASK_UDS_SERVER);
                len = uds_continue(&uds, uds_rsp, sizeof uds_rsp, &done, node_ms());
                respond(len);
            }
            uint8_t reset = uds_take_reset(&uds);
            if (reset != 0u) {
                vTaskDelay(pdMS_TO_TICKS(20)); /* FW-UDS-04: response fully sent */
                node_log_flush_for_reset();
                hal_reset(reset);
            }
            uint16_t quiet_s;
            if (quiet_take_request(&g_quiet, &quiet_s)) {
                g_mon[TASK_UDS_SERVER].budget_cycles = 0; /* a declared sleep, not a job */
                node_quiet(quiet_s);
                long_op = true;
            }
            if (!long_op) {
                job_end(TASK_UDS_SERVER, release, TASK_UDS_SERVER_DEADLINE_MS);
            } else {
                mon_job_start(&g_mon[TASK_UDS_SERVER]);
            }
        }
        checkin(TASK_UDS_SERVER);
    }
}

/* ---- DIDs (docs/can/uds-application.md) ----------------------------------- */

static uint8_t reset_history[16] __attribute__((section(".noinit")));

static int did_read(void *ctx, uint16_t did, uint8_t *o, uint16_t cap)
{
    (void)ctx;
    switch (did) {
    case UDS_DID_BOOT_SOFTWARE_ID:
        if (cap < 16u) {
            return -0x14;
        }
        memset(o, 0, 16);
        memcpy(o, "repo2-bl", 8); /* repo 2's boot share string, when exposed */
        return 16;
    case UDS_DID_ECU_SERIAL:
        hal_unique_id(o);
        return 12;
    case UDS_DID_APP_VERSION:
        o[0] = NODE_VERSION_MAJOR;
        o[1] = NODE_VERSION_MINOR;
        o[2] = NODE_VERSION_PATCH;
        o[3] = 0;
        memset(&o[4], 0, 4);
        return 8;
    case UDS_DID_HARDWARE_VERSION:
        o[0] = 'C';
        o[1] = g_node.acc_part;
        o[2] = g_node.env_part;
        o[3] = 0;
        return 4;
    case UDS_DID_BOOT_SLOT_STATE:
        return boot_glue_did_fd00(o) == 32 ? 32 : -(int)UDS_NRC_CONDITIONS_NOT_CORRECT;
    case UDS_DID_BOOT_SHARE: { /* repo 2's layout: the share's first 200 bytes */
        boot_share_t bs;
        bool ok = boot_share_parse((const uint8_t *)BOOT_SHARE_ADDR, crc32, &bs);
        int n = boot_did_fd01(ok ? (const uint8_t *)BOOT_SHARE_ADDR : NULL, o, cap);
        return n > 0 ? n : -(int)UDS_NRC_GENERAL_REJECT;
    }
    case UDS_DID_BOOT_COUNTERS: {
        int n = boot_glue_did_fd02(link.err_overflow, hal_can_busoff_count(), o, cap);
        return n > 0 ? n : -(int)UDS_NRC_CONDITIONS_NOT_CORRECT;
    }
    case UDS_DID_EXECUTION_MODE: /* 0x00: the application (the bootloader answers 0x01) */
        return boot_did_fd10(o, cap) == 1 ? 1 : -(int)UDS_NRC_GENERAL_REJECT;
    case UDS_DID_LAST_CRASH: { /* always answered: 01 00 00 00 with no record */
        static bool read_once;
        const bm_crash_record_v1 *r = bm_diag_bkp_record();
        bool valid = r != NULL && r->magic == BM_CRASH_MAGIC;
        int n =
            crash_did_fd23(valid ? (const uint8_t *)r : NULL, crash_ext_bytes(), read_once, o, cap);
        read_once = true;
        return n > 0 ? n : -(int)UDS_NRC_GENERAL_REJECT;
    }
    case UDS_DID_TASK_TIMING: {
        uint16_t n = 0, pos = 2;
#define ROW(id, name, prio, t, d, b, s, tr, w, e)                                                  \
    if (pos + 16u <= cap) {                                                                        \
        o[pos] = tr;                                                                               \
        o[pos + 1] = prio;                                                                         \
        o[pos + 2] = (uint8_t)(t);                                                                 \
        o[pos + 3] = (uint8_t)((t) >> 8);                                                          \
        o[pos + 4] = (uint8_t)(d);                                                                 \
        o[pos + 5] = (uint8_t)((d) >> 8);                                                          \
        uint32_t r_ = g_mon[id].max_resp_ms * 1000u, c_ = g_mon[id].max_job_cycles / 168u;         \
        memcpy(&o[pos + 6], &r_, 4);                                                               \
        memcpy(&o[pos + 10], &c_, 4);                                                              \
        o[pos + 14] = (uint8_t)(g_mon[id].misses > 255u ? 255u : g_mon[id].misses);                \
        o[pos + 15] = (uint8_t)(g_mon[id].overruns > 255u ? 255u : g_mon[id].overruns);            \
        pos = (uint16_t)(pos + 16u);                                                               \
        n++;                                                                                       \
    }
        TASKSET_TABLE(ROW)
#undef ROW
        o[0] = 1;
        o[1] = (uint8_t)n;
        return pos;
    }
    case UDS_DID_STACK_REPORT: {
        uint16_t pos = 2;
        uint8_t n = 0;
        for (uint32_t i = 0; i < TASKSET_COUNT && pos + 8u <= cap; i++) {
            if (slots[i].h == NULL) {
                continue;
            }
            uint32_t free_w = uxTaskGetStackHighWaterMark(slots[i].h);
            uint16_t size = 0;
#define SZ(id, name, prio, t, d, b, s, tr, w, e)                                                   \
    if (id == (task_id_t)i) {                                                                      \
        size = s;                                                                                  \
        o[pos] = tr;                                                                               \
    }
            TASKSET_TABLE(SZ)
#undef SZ
            o[pos + 1] = (uint8_t)(size ? free_w * 100u / size : 0u);
            memcpy(&o[pos + 2], &size, 2);
            memcpy(&o[pos + 4], &free_w, 2);
            memcpy(&o[pos + 6], &size, 2);
            pos = (uint16_t)(pos + 8u);
            n++;
        }
        o[0] = 1;
        o[1] = n;
        memset(&o[pos], 0, 4); /* MSP report: from repo 1's MSP paint, pending */
        return pos + 4;
    }
    case UDS_DID_EVENT_LOG_TAIL:
        return evlog_tail(&g_log, o, cap);
    case UDS_DID_POWER_STATS: {
        uint32_t v[8] = {g_node.pwr_ms[0],       g_node.pwr_ms[1],
                         g_node.pwr_ms[2],       g_node.pwr_stop_entries,
                         g_node.pwr_stop_aborts, g_node.pwr_wake_rtc,
                         g_node.pwr_wake_other,  0};
        memcpy(o, v, 32);
        return 32;
    }
    case UDS_DID_LIVE_SENSORS:
        memset(o, 0, 24);
        memcpy(&o[0], &g_node.acc, 6);
        memcpy(&o[6], &g_node.vib.rms_dmg, 2);
        memcpy(&o[8], &g_node.vib.peak_mg, 2);
        memcpy(&o[10], &g_node.env.temp_cdeg, 2);
        memcpy(&o[12], &g_node.env.rh_cpct, 2);
        {
            uint32_t pa = (uint32_t)g_node.env.press_2pa * 2u;
            memcpy(&o[14], &pa, 4);
        }
        o[18] = (uint8_t)((g_node.degraded & 3u) | (g_node.env_stale ? 4u : 0u));
        o[19] = g_node.acc_part;
        return 24;
    case UDS_DID_RESET_HISTORY:
        memcpy(o, reset_history, 16);
        return 16;
    default:
        return -(int)UDS_NRC_REQUEST_OUT_OF_RANGE;
    }
}

/* ---- telemetry (6.17): frames ordered by ID inside can_tx ------------------- */

static void can_tx_task(void *arg)
{
    (void)arg;
    static uint8_t ctr[6];
    TickType_t last = xTaskGetTickCount();
    for (uint32_t k = 0;; k++) {
        TickType_t release = last;
        injected_work(TASK_CAN_TX);
        can_frame_t f;
        uint8_t n = g_node.node;
        if (k % 10u == 0u) {
            can_pack_acc_summary(&f, n, &g_node.acc);
            can_e2e_seal(
                &f, (uint8_t)(((g_node.degraded & 1u) ? 1u : 0u) | (g_node.acc_overrun ? 2u : 0u)),
                ctr[0]++);
            can_out(&f);
        }
        if (k % 100u == 0u) {
            can_pack_acc_vib(&f, n, &g_node.vib);
            can_e2e_seal(&f, (g_node.degraded & 1u) ? 1u : 0u, ctr[1]++);
            can_out(&f);
            can_pack_env(&f, n, &g_node.env);
            can_e2e_seal(
                &f, (uint8_t)(((g_node.degraded & 2u) ? 1u : 0u) | (g_node.env_stale ? 2u : 0u)),
                ctr[2]++);
            can_out(&f);
        }
        if (k % 100u == 0u || g_node.status_now) { /* 1 s, or at once on a state change */
            g_node.status_now = false;
            node_status_t st = {.state = g_node.state,
                                .active_slot = g_node.active_slot,
                                .trial = g_node.trial,
                                .confirmed = g_node.confirmed,
                                .reset_cause = g_node.reset_cause,
                                .uptime_min = (uint16_t)(node_ms() / 60000u),
                                .busoff = can_sat8(hal_can_busoff_count()),
                                .degraded = g_node.degraded};
            can_pack_node_status(&f, n, &st);
            can_e2e_seal(&f, 0, ctr[3]++);
            can_out(&f);
        }
        if (k % 500u == 0u) {
            uint32_t misses = 0, overruns = 0;
            for (uint32_t i = 0; i < TASKSET_COUNT; i++) {
                misses += g_mon[i].misses;
                overruns += g_mon[i].overruns;
            }
            timing_stats_t ts = {.cpu_half_pct = 0,
                                 .min_stack_margin_pct = 0xFF,
                                 .min_margin_task = 0xFF,
                                 .misses = can_sat8(misses),
                                 .overruns = can_sat8(overruns),
                                 .acc_worst_pct_d = can_sat8(g_mon[TASK_ACC_TASK].max_resp_ms *
                                                             100u / TASK_ACC_TASK_DEADLINE_MS)};
            can_pack_timing_stats(&f, n, &ts);
            can_e2e_seal(&f, 0, ctr[4]++);
            can_out(&f);
        }
        g_node.uds_vetoes = (g_node.uds_vetoes & ~(uint32_t)PWR_VETO_CANTX) |
                            (hal_can_tx_pending() ? PWR_VETO_CANTX : 0u);
        if (inject_starve != TASK_CAN_TX) {
            checkin(TASK_CAN_TX);
        }
        job_end(TASK_CAN_TX, release, TASK_CAN_TX_DEADLINE_MS);
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TASK_CAN_TX_PERIOD_MS));
    }
}

/* ---- sensors (6.15, 6.16) ----------------------------------------------- */

static acc_filter_t accf;

/* ---- accelerometer samples from repo 1's FIFO callback (FW-ACC-02, 03) ----
 * The watermark callback (interrupt, level 8) copies its samples into a
 * single-producer, single-consumer ring and notifies acc_task; acc_task is
 * the only reader. 64 entries hold 8 watermarks. */
#define ACC_RING 64u
static int16_t acc_ring[ACC_RING][3];
static volatile uint32_t acc_head, acc_tail, acc_lost, acc_fifo_ovr;
/* Set by acc_task when it runs (.bss, zero at reset): before that the
 * callback may already fire (the FIFO starts before the first kernel call,
 * BASEPRI still 0) and only fills the ring. */
static volatile bool acc_task_ready;
/* The job's release is the watermark interrupt, not the moment acc_task
 * gets the CPU: interference delays the wake, and a release taken at the
 * wake would hide the miss (found by T-FI-02). The first watermark not yet
 * consumed sets it; acc_task clears it. */
static volatile TickType_t acc_release;
static volatile bool acc_release_set;

static void acc_fifo_isr(const int16_t (*mg)[3], uint8_t n, bool overrun)
{
    if (!acc_release_set) {
        acc_release = xTaskGetTickCountFromISR();
        acc_release_set = true;
    }
    for (uint8_t i = 0; i < n; i++) {
        if (acc_head - acc_tail < ACC_RING) {
            memcpy(acc_ring[acc_head % ACC_RING], mg[i], sizeof acc_ring[0]);
            __asm volatile("dmb" ::: "memory"); /* the sample before the index */
            acc_head++;
        } else {
            acc_lost++;
        }
    }
    if (overrun) {
        acc_fifo_ovr++;
    }
    if (acc_task_ready) {
        BaseType_t w = pdFALSE;
        vTaskNotifyGiveFromISR(slots[TASK_ACC_TASK].h, &w);
        portYIELD_FROM_ISR(w);
    }
}

static void acc_publish(void)
{
    g_node.acc.ax = (int16_t)accf.out[0];
    g_node.acc.ay = (int16_t)accf.out[1];
    g_node.acc.az = (int16_t)accf.out[2];
}

static void acc_publish_vib(void)
{
    if (accf.rms_ready) {
        accf.rms_ready = false;
        g_node.vib.rms_dmg = (uint16_t)(accf.rms * 10.0f);
        g_node.vib.peak_mg = (uint16_t)accf.last_peak;
        g_node.vib.samples = accf.last_n;
    }
}

/* 400 Hz from the FIFO: one job per watermark (8 samples, 20 ms). Waits at
 * most two watermark periods plus 10 ms; a missing watermark is repo 1's
 * stall check (bm_acc_poll re-reads the FIFO) and an ACC_STALL event. */
static void acc_task_fifo(void)
{
    /* what was lost before this task ran (boot) is not an overrun */
    acc_tail = acc_head;
    uint32_t ovr_seen = acc_fifo_ovr, lost_seen = acc_lost, stalls = 0;
    acc_task_ready = true;
    for (;;) {
        bool woke =
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2u * TASK_ACC_TASK_PERIOD_MS + 10u)) != 0u;
        TickType_t release;
        taskENTER_CRITICAL();
        release = acc_release_set ? acc_release : xTaskGetTickCount();
        acc_release_set = false;
        taskEXIT_CRITICAL();
        injected_work(TASK_ACC_TASK);
        hal_acc_poll(node_ms());
        if (!woke && ++stalls == 3u) {
            node_log(EV_ACC_STALL, EVL_WARN, 0, 0); /* once per stretch of misses */
        } else if (woke) {
            stalls = 0;
        }
        while (acc_tail != acc_head) {
            const int16_t *s = acc_ring[acc_tail % ACC_RING];
            if (acc_filter_push(&accf, s[0], s[1], s[2])) {
                acc_publish();
            }
            acc_tail++;
        }
        acc_publish_vib();
        uint32_t ovr = acc_fifo_ovr + acc_lost;
        if (ovr != ovr_seen + lost_seen) {
            node_log(EV_ACC_OVERRUN, EVL_WARN, ovr, 0);
            ovr_seen = acc_fifo_ovr;
            lost_seen = acc_lost;
        }
        if (inject_starve != TASK_ACC_TASK) {
            checkin(TASK_ACC_TASK);
        }
        job_end(TASK_ACC_TASK, release, TASK_ACC_TASK_DEADLINE_MS);
    }
}

/* 100 Hz polled (LIS302DL, or a LIS3DSH whose FIFO did not start): one
 * sample per 20 ms job held for the 8 filter steps. */
static void acc_task(void *arg)
{
    (void)arg;
    acc_filter_init(&accf);
    if (g_node.acc_fifo) {
        acc_task_fifo();
    }
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        TickType_t release = last;
        injected_work(TASK_ACC_TASK);
        int16_t x, y, z;
        if ((g_node.degraded & 1u) == 0u && hal_acc_read(&x, &y, &z) == 0) {
            for (int i = 0; i < 8; i++) {
                if (acc_filter_push(&accf, x, y, z)) {
                    g_node.acc.ax = (int16_t)accf.out[0];
                    g_node.acc.ay = (int16_t)accf.out[1];
                    g_node.acc.az = (int16_t)accf.out[2];
                }
            }
            if (accf.rms_ready) {
                accf.rms_ready = false;
                g_node.vib.rms_dmg = (uint16_t)(accf.rms * 10.0f);
                g_node.vib.peak_mg = (uint16_t)accf.last_peak;
                g_node.vib.samples = accf.last_n;
            }
        } else {
            g_node.acc = (acc_summary_t){0x7FFF, 0x7FFF, 0x7FFF}; /* not available */
            g_node.vib = (acc_vib_t){0xFFFF, 0xFFFF, 0xFFFF};
        }
        if (inject_starve != TASK_ACC_TASK) {
            checkin(TASK_ACC_TASK);
        }
        job_end(TASK_ACC_TASK, release, TASK_ACC_TASK_DEADLINE_MS);
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TASK_ACC_TASK_PERIOD_MS));
    }
}

static bme280_calib_t cal;

static void env_task(void *arg)
{
    (void)arg;
    env_filter_t ef = {0};
    uint32_t errors = 0;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        TickType_t release = last;
        int32_t at, ap, ah, tf;
        int env_rc = (g_node.degraded & 2u) == 0u ? hal_env_start() : -1;
        if (env_rc == 0) {
            vTaskDelay(pdMS_TO_TICKS(10)); /* forced conversion, x1 oversampling */
            env_rc = hal_env_fetch(&at, &ap, &ah);
        }
        if (env_rc == 0) {
            errors = 0;
            float t = (float)bme280_temp(&cal, at, &tf) / 100.0f;
            float p = (float)bme280_press(&cal, ap, tf) / 256.0f;
            float h = (float)bme280_hum(&cal, ah, tf) / 1024.0f;
            bool ok = env_filter_push(&ef, t, h, p);
            if (!ok) { /* out of the FW-ENV-05 range: log what was seen */
                node_log(EV_ENV_ERROR, EVL_WARN, (uint32_t)(int32_t)(ef.t_c * 100.0f),
                         ((uint32_t)(ef.rh * 100.0f) << 20) | ((uint32_t)ef.p_pa & 0xFFFFFu));
            }
            g_node.env.temp_cdeg = ok ? (int16_t)(ef.t_c * 100.0f) : 0x7FFF;
            g_node.env.rh_cpct = ok ? (uint16_t)(ef.rh * 100.0f) : 0xFFFF;
            g_node.env.press_2pa = ok ? (uint16_t)(ef.p_pa / 2.0f) : 0xFFFF;
            g_node.env_stale = false;
        } else if (++errors >= 3u) { /* FW-ENV-06 */
            if ((g_node.degraded & 2u) == 0u) {
                node_log(EV_ENV_ERROR, EVL_WARN, 1, errors);
            }
            g_node.degraded |= 2u;
            g_node.env = (env_frame_t){0x7FFF, 0xFFFF, 0xFFFF};
            g_node.env_stale = true;
        }
        if (inject_starve != TASK_ENV_TASK) {
            checkin(TASK_ENV_TASK);
        }
        job_end(TASK_ENV_TASK, release, TASK_ENV_TASK_DEADLINE_MS);
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TASK_ENV_TASK_PERIOD_MS));
    }
}

/* ---- supervisor, health, logger --------------------------------------------- */

static void supervisor_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        injected_work(TASK_SUPERVISOR); /* T-FI-02 */
        uint32_t now = node_ms();
        {
            /* received frames lost on the way in: logged when the totals
             * change, so a bus capture is not needed to see it (M13e) */
            static uint32_t fovr_seen, drop_seen;
            uint32_t fovr, drop;
            hal_can_rx_loss(&fovr, &drop);
            if (fovr != fovr_seen || drop != drop_seen) {
                node_log(EV_CAN_RX_LOSS, EVL_WARN, fovr, drop);
                fovr_seen = fovr;
                drop_seen = drop;
            }
        }
        checkin(TASK_SUPERVISOR); /* watched too: a dead supervisor is the IWDG's job */
        bool trial_late = g_node.trial && !g_node.confirmed && now > HEALTH_WINDOW_MS;
        if (wdg_evaluate(&g_wdg, now, trial_late)) {
            hal_iwdg_kick();
            hal_leds(LED_HEARTBEAT, 0);
        } else if (g_wdg.starved && g_node.state != NODE_STATE_FAULT) {
            node_log(EV_WDG_STARVED, EVL_FATAL, g_wdg.crumb.task, g_wdg.crumb.last_checkin);
            g_node.state = NODE_STATE_FAULT; /* stop kicking: the IWDG resets (FW-WDG-03) */
            hal_leds(LED_FAULT, LED_HEARTBEAT);
        }
        g_node.pwr_ms[0] = now;
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TASK_SUPERVISOR_PERIOD_MS));
    }
}

static void health_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    bool boot_ok_marked = false;
    for (;;) {
        /* SB-REC-06 boot OK mark (shared contract 00-index.md): repo 2's
         * bootloader counts every jump into the application in RTC_BKP1R
         * and enters recovery at 5, whatever the slots say. Clear it once
         * this image is confirmed and every task has checked in for three
         * windows: at once after bs_confirm_current() for a trial, within
         * seconds of start-up otherwise. BKP1R is the only bootloader
         * register the application may write. Found in M13e round 9: the
         * sixth boot went to recovery. */
        if (!boot_ok_marked && g_node.confirmed && g_wdg.good_windows >= 3u) {
            hal_boot_ok();
            boot_ok_marked = true;
        }
        if (g_node.trial && !g_node.confirmed) {
            health_snapshot_t s = {.elapsed_ms = node_ms(),
                                   .good_windows = g_wdg.good_windows,
                                   .heartbeat_seen = g_node.heartbeat_seen,
                                   .busoff_count = hal_can_busoff_count(),
                                   .sensors_present = (uint8_t)(~g_node.degraded & 3u),
                                   .sensors_expected = (uint8_t)(~g_node.degraded & 3u),
                                   .min_stack_margin_pct = 25,
                                   .fault_since_boot = g_node.fault_since_boot,
                                   .ms_since_last_miss = UINT32_MAX};
            uint32_t why = 0;
            health_verdict_t v = health_eval(&s, &why);
            if (v == HEALTH_PASS && boot_glue_confirm() == 0) {
                g_node.confirmed = true; /* FW-HLT-03 */
                g_node.state = NODE_STATE_RUNNING;
                node_log(EV_IMAGE_CONFIRMED, EVL_INFO, NODE_VERSION, 0);
                hal_leds(0, LED_TRIAL);
            } else if (v == HEALTH_FAIL) {
                node_log(EV_HEALTH_FAIL, EVL_ERROR, why, 0); /* FW-HLT-04 */
                node_log_flush_for_reset();
                hal_reset(UDS_RESET_HARD);
            }
        }
        checkin(TASK_HEALTH_TASK);
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TASK_HEALTH_TASK_PERIOD_MS));
    }
}

static void logger_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        evlog_rec_t r;
        uint32_t dropped = 0;
        uint8_t p[16], fr[24];
        while (evlog_get(&g_log, &r, &dropped)) {
            evlog_pack(&r, p);
            size_t n = evlog_frame(p, sizeof p, fr);
            (void)bm_uart_write(fr, n); /* COBS stream on USART2 (FW-LOG-04) */
        }
        if (dropped != 0u) {
            node_log(EV_LOG_DROPPED, EVL_WARN, dropped, 0); /* FW-LOG-07 */
        }
        evlog_seal(&g_log);
        checkin(TASK_LOGGER_TASK);
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TASK_LOGGER_TASK_PERIOD_MS));
    }
}

/* ---- creation ------------------------------------------------------------- */

static void create(task_id_t id, TaskFunction_t fn, const char *name, StackType_t *stack,
                   uint32_t words, UBaseType_t prio, uint8_t trace)
{
    slots[id].h = xTaskCreateStatic(fn, name, words, NULL, prio, stack, &slots[id].tcb);
    /* trace ID in the low byte, task_id_t in the next one (see os_hooks.c) */
    vTaskSetTaskNumber(slots[id].h, ((UBaseType_t)id << 8) | trace);
}

static uint32_t evlog_crc(const void *p, size_t n)
{
    const uint8_t *b = p;
    uint32_t c = 0xFFFFFFFFu;
    while (n-- > 0u) {
        c ^= *b++;
        for (int i = 0; i < 8; i++) {
            c = (c & 1u) != 0u ? (c >> 1) ^ 0xEDB88320u : c >> 1;
        }
    }
    return ~c;
}

/* Attach the event ring first thing, so start-up events are kept. */
void node_log_init(void) { (void)evlog_attach(&g_log, evlog_crc, node_ms); }

void node_tasks_create(void)
{
    memmove(&reset_history[2], &reset_history[0], 14);
    reset_history[0] = g_node.reset_cause;
    reset_history[1] = 0xFF;
    node_log(EV_BOOT, EVL_INFO, g_node.reset_cause, NODE_VERSION);

    wdg_init(&g_wdg, (uint8_t)TASKSET_COUNT, 0);
#define WDG(id, name, prio, t, d, b, s, tr, w, e)                                                  \
    wdg_configure(&g_wdg, id, w, e != 0u);                                                         \
    g_mon[id].budget_cycles = (b) * (configCPU_CLOCK_HZ / 1000000u);
    TASKSET_TABLE(WDG)
#undef WDG
    /* Only tasks that close their jobs with job_end() are budget-checked;
     * the others never reset their cycle count (found in Renode: the
     * supervisor reported a 1.6 M cycle "overrun" after 10 ms). */
    g_mon[TASK_SUPERVISOR].budget_cycles = 0;
    g_mon[TASK_ISOTP_RX].budget_cycles = 0;
    g_mon[TASK_HEALTH_TASK].budget_cycles = 0;
    g_mon[TASK_LOGGER_TASK].budget_cycles = 0;

    rxq = xQueueCreateStatic(24, sizeof(can_frame_t), (uint8_t *)rxq_buf, &rxq_s);
    isotp_init(&link, (uint16_t)(UDS_ID_PHYS_RESP_BASE + g_node.node - 1u), isotp_send_frame, NULL);
    upd_init(&upd, &g_flash_if, &g_boot_if, &g_verify_if, node_ms);
    upd.on_state = on_upd_state;
    upd_binding.upd = &upd;
    upd_binding.inject = inject;
    upd_binding.reset = hal_reset;
    upd_binding.quiet = &g_quiet;
    upd_uds_bind(&upd_binding);
    uds_init(&uds, did_read, NULL, &upd_binding.ops);
    (void)hal_can_init((uint8_t)(g_node.node - 1u), can_rx_isr, can_wake_isr);

#define MK(id, fn, nm)                                                                             \
    create(id, fn, #nm, nm##_stack, sizeof nm##_stack / sizeof(StackType_t), id##_PRIO,            \
           id##_TRACE_ID)
    MK(TASK_SUPERVISOR, supervisor_task, supervisor);
    MK(TASK_ISOTP_RX, isotp_rx_task, isotp_rx);
    MK(TASK_ACC_TASK, acc_task, acc_task);
    MK(TASK_CAN_TX, can_tx_task, can_tx);
    MK(TASK_UDS_SERVER, uds_task, uds_server);
    MK(TASK_ENV_TASK, env_task, env_task);
    MK(TASK_HEALTH_TASK, health_task, health_task);
    MK(TASK_LOGGER_TASK, logger_task, logger_task);
#undef MK
}

/* FW-ARC-06: one inheritance mutex owns the shared I2C1 bus (BME280 and the
 * CS43L22). Before the scheduler runs, the hooks do nothing. */
static StaticSemaphore_t i2c_mutex_s CCM;
static SemaphoreHandle_t i2c_mutex;

static void i2c_lock(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        (void)xSemaphoreTake(i2c_mutex, portMAX_DELAY);
    }
}

static void i2c_unlock(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        (void)xSemaphoreGive(i2c_mutex);
    }
}

/* Called before the scheduler with the sensor probes (FW-ACC-01, FW-ENV-01). */
void node_sensors_init(void)
{
    /* Probe before the first FreeRTOS call: any kernel call before the
     * scheduler starts leaves BASEPRI at 0x50 (uxCriticalNesting starts
     * non-zero), which masks repo 1's interrupt-driven I2C at priority 5.
     * Found in Renode: chip ID 0 and 40 s of timeouts. */
    uint8_t a[26], b[7];
    int arc = hal_acc_init(&g_node.acc_part);
    if (arc != 0) {
        g_node.degraded |= 1u;
        node_log(EV_ACC_STALL, EVL_ERROR, (uint32_t)arc, g_node.acc_part);
    } else {
        /* 400 Hz with the FIFO where the part has one (LIS3DSH), started
         * here before any kernel call (E10: repo 1's SPI must not be masked
         * by BASEPRI); callbacks before acc_task runs only fill acc_ring */
        g_node.acc_fifo = hal_acc_start_fifo(acc_fifo_isr) == 0;
    }
    if (hal_env_init(&g_node.env_part, a, b) != 0) {
        g_node.degraded |= 2u;
    } else {
        bme280_parse_calib(a, b, &cal);
    }
    node_log(EV_SENSOR_PART, EVL_INFO, g_node.acc_part, g_node.env_part);
    i2c_mutex = xSemaphoreCreateMutexStatic(&i2c_mutex_s);
    hal_i2c_set_lock(i2c_lock, i2c_unlock);
}

/* ---- fatal path: crash record with the RTOS extension (FW-FLT-02, 03) ------- */

static uint8_t crash_ext[CRASH_EXT_SIZE] __attribute__((section(".noinit")));

static const uint8_t *crash_ext_bytes(void) { return crash_ext; }

/* Fill the RTOS extension from the static task table only (FW-FLT-02): safe
 * from a fault handler, because no kernel list is walked. */
void node_crash_ext_fill(uint8_t fault_class, bool handler_mode)
{
    /* static: the fault hook may run on a nearly full task stack (assert and
     * WWDG paths); only one crash path runs at a time. */
    static crash_ext_t x;
    memset(&x, 0, sizeof x);
    x.fault_class = fault_class;
    x.handler_mode = handler_mode;
    x.cur_trace = node_current_trace();
    for (uint32_t i = 0; i < TASKSET_COUNT && i < CRASH_EXT_MAX_TASKS; i++) {
        if (slots[i].h != NULL) {
            x.tasks[x.ntasks++] = (crash_task_t){(uint8_t)i, 0, 0, 0};
        }
    }
    crash_ext_encode(&x, crash_ext);
}

/* Send every record the logger has not sent yet, polled. */
static void log_drain_polled(void)
{
    evlog_rec_t r;
    uint8_t p[16], fr[24];
    while (evlog_get(&g_log, &r, NULL)) {
        evlog_pack(&r, p);
        bm_uart_panic_write(fr, evlog_frame(p, sizeof p, fr));
    }
    evlog_seal(&g_log);
}

/* Before a commanded reset (ECUReset, a failed health check): the logger
 * drains the ring once a second and .noinit does not survive every reset
 * path (repo 2's bootloader runs in between; Renode clears RAM), so the last
 * second of events, the update's check result among them, was lost. The
 * scheduler is suspended so the logger cannot write meanwhile; the transfer
 * it may have started is flushed first. */
void node_log_flush_for_reset(void)
{
    vTaskSuspendAll();
    (void)bm_uart_flush(200u);
    log_drain_polled();
    (void)xTaskResumeAll();
}

void node_fatal(uint8_t fault_class, uint32_t pc_or_line)
{
    __asm volatile("cpsid i");
    crash_ext_t x;
    memset(&x, 0, sizeof x);
    x.fault_class = fault_class;
    x.cur_trace = node_current_trace();
    uint32_t ipsr;
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    x.handler_mode = (ipsr & 0x1FFu) != 0u;
    for (uint32_t i = 0; i < TASKSET_COUNT && i < CRASH_EXT_MAX_TASKS; i++) {
        if (slots[i].h != NULL) { /* reads the static table, never the kernel lists */
            x.tasks[x.ntasks++] = (crash_task_t){(uint8_t)i, 0, 0, 0};
        }
    }
    crash_ext_encode(&x, crash_ext);
    evlog_put(&g_log, EV_FAULT_RECORD, EVL_FATAL, x.cur_trace, fault_class, pc_or_line);
    /* Flush what the logger has not sent yet with the polled panic writer:
     * the records also survive in .noinit, but the console then shows why
     * the node reset even when nothing reads the ring after the reboot. */
    log_drain_polled();
    hal_reset(UDS_RESET_HARD);
}
