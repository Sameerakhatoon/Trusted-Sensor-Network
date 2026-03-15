/*
 * node.h - state shared between the product tasks. Every field has one
 * writer (FW-ARC-05); readers take snapshots. Everything else moves through
 * queues, task notifications or the event log.
 */
#ifndef NODE_H
#define NODE_H

#include <stdbool.h>
#include <stdint.h>

#include "can_frames.h"
#include "crash_ext.h"
#include "evlog.h"
#include "sensors.h"
#include "supervise.h"
#include "task_config.h"

#define NODE_VERSION_MAJOR 0u
#define NODE_VERSION_MINOR 2u
#define NODE_VERSION_PATCH 0u

/* Longest tickless Stop while the accelerometer FIFO runs: its watermark
 * interrupt is not seen during a Stop and the FIFO holds 80 ms at 400 Hz. */
#define NODE_STOP_MAX_WITH_FIFO_MS 60u
#define NODE_VERSION ((NODE_VERSION_MAJOR << 24) | (NODE_VERSION_MINOR << 16) | (NODE_VERSION_PATCH << 8))

typedef struct {
    uint8_t node;          /* 1..8 from repo 2's CONFIG record (FW-CAN-01) */
    uint8_t state;         /* node_state_t, written by the supervisor */
    uint8_t active_slot;
    bool trial;
    bool confirmed;
    uint8_t reset_cause;
    uint8_t degraded;      /* bit 0 acc, 1 env, 2 log, 3 time */
    uint8_t acc_part, env_part;
    bool acc_fifo;         /* LIS3DSH at 400 Hz with the FIFO (else polled 100 Hz) */
    bool heartbeat_seen;   /* written by isotp_rx on GW_HEARTBEAT */
    bool fault_since_boot;
    acc_summary_t acc;     /* written by acc_task */
    acc_vib_t vib;
    bool acc_overrun;
    env_frame_t env;       /* written by env_task */
    bool env_stale;
    uint32_t pwr_ms[3];    /* run, sleep, stop (DID 0xFD24) */
    uint32_t pwr_stop_entries, pwr_stop_aborts, pwr_wake_rtc, pwr_wake_other;
    uint32_t uds_vetoes;   /* PWR_VETO_* set by the diagnostic tasks */
} node_t;

extern node_t g_node;
extern evlog_ring_t g_log;
extern wdg_sup_t g_wdg;
extern mon_task_t g_mon[TASKSET_COUNT];

void node_log(uint16_t id, uint8_t level, uint32_t a0, uint32_t a1);
uint32_t node_ms(void);
uint8_t node_current_trace(void);
/* A crash record with the RTOS extension, then a reset (FW-FLT-03). */
void node_fatal(uint8_t fault_class, uint32_t pc_or_line) __attribute__((noreturn));
void node_yield_from_isr(bool woken);
void node_tasks_create(void);

#endif
