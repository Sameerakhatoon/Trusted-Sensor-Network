/*
 * can_frames.h - pack and unpack the node's telemetry frames (spec 6.17).
 *
 * Layouts and IDs come from the generated can_ids.h; this file only moves
 * fields into bytes. Pure C with no hardware access, tested on the host
 * (T-HOST-14) against the golden vectors shared with repo 4.
 */
#ifndef CAN_FRAMES_H
#define CAN_FRAMES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "can_ids.h"

typedef struct {
    uint16_t id;
    uint8_t dlc;
    uint8_t data[8];
} can_frame_t;

typedef struct {
    int16_t ax, ay, az; /* mg, 0x7FFF = not available */
} acc_summary_t;

typedef struct {
    uint16_t rms_dmg;  /* 0.1 mg */
    uint16_t peak_mg;
    uint16_t samples;
} acc_vib_t;

typedef struct {
    int16_t temp_cdeg;   /* 0.01 C */
    uint16_t rh_cpct;    /* 0.01 %RH */
    uint16_t press_2pa;  /* 2 Pa */
} env_frame_t;

typedef struct {
    uint8_t state;       /* node_state_t */
    uint8_t active_slot; /* 0 A, 1 B */
    bool trial;
    bool confirmed;
    uint8_t reset_cause; /* reset_cause_t, 5 bits */
    uint16_t uptime_min;
    uint8_t busoff;
    uint8_t degraded;    /* bit 0 acc, 1 env, 2 log, 3 time */
} node_status_t;

typedef struct {
    uint8_t cpu_half_pct;
    uint8_t min_stack_margin_pct;
    uint8_t min_margin_task;
    uint8_t misses;
    uint8_t overruns;
    uint8_t acc_worst_pct_d;
} timing_stats_t;

typedef struct {
    uint8_t fault_class; /* fault_class_t */
    uint8_t task_id;
    uint32_t pc;
} node_fault_t;

typedef struct {
    uint32_t time_s;
    uint8_t state;
} gw_heartbeat_t;

uint8_t can_crc8(const uint8_t *p, size_t n);
/* Fill bytes 6 and 7 of an 8-byte frame (FW-CAN-03). */
void can_e2e_seal(can_frame_t *f, uint8_t status, uint8_t counter);
bool can_e2e_check(const can_frame_t *f);
static inline uint8_t can_e2e_counter(const can_frame_t *f) { return f->data[6] & 0x0Fu; }
static inline uint8_t can_e2e_status(const can_frame_t *f) { return (uint8_t)(f->data[6] >> 4); }

void can_pack_acc_summary(can_frame_t *f, uint8_t node, const acc_summary_t *v);
void can_pack_acc_vib(can_frame_t *f, uint8_t node, const acc_vib_t *v);
void can_pack_env(can_frame_t *f, uint8_t node, const env_frame_t *v);
void can_pack_node_status(can_frame_t *f, uint8_t node, const node_status_t *v);
void can_pack_timing_stats(can_frame_t *f, uint8_t node, const timing_stats_t *v);
void can_pack_node_fault(can_frame_t *f, uint8_t node, const node_fault_t *v);
void can_pack_gw_heartbeat(can_frame_t *f, const gw_heartbeat_t *v);

void can_unpack_acc_summary(const can_frame_t *f, acc_summary_t *v);
void can_unpack_acc_vib(const can_frame_t *f, acc_vib_t *v);
void can_unpack_env(const can_frame_t *f, env_frame_t *v);
void can_unpack_node_status(const can_frame_t *f, node_status_t *v);
void can_unpack_timing_stats(const can_frame_t *f, timing_stats_t *v);
void can_unpack_node_fault(const can_frame_t *f, node_fault_t *v);
bool can_unpack_gw_heartbeat(const can_frame_t *f, gw_heartbeat_t *v);

/* Saturating helpers used when filling counters into 8-bit fields. */
static inline uint8_t can_sat8(uint32_t v) { return v > 0xFEu ? 0xFEu : (uint8_t)v; }

#endif
