/*
 * can_frames.c - telemetry frame encoding (spec 6.17, ADR-008).
 *
 * CRC-8 per SAE J1850 (polynomial 0x1D, init 0xFF, final XOR 0xFF, MSB
 * first), the variant AUTOSAR E2E profile 1 uses. It is computed over the
 * 11-bit identifier as two bytes, high byte first, then data bytes 0 to 6,
 * so a payload delivered under the wrong ID fails the check.
 */
#include "can_frames.h"

uint8_t can_crc8(const uint8_t *p, size_t n)
{
    uint8_t crc = CAN_E2E_CRC_INIT;
    while (n-- > 0u) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            uint32_t c = (uint32_t)crc << 1;
            if ((crc & 0x80u) != 0u) {
                c ^= CAN_E2E_CRC_POLY;
            }
            crc = (uint8_t)(c & 0xFFu);
        }
    }
    return (uint8_t)(crc ^ CAN_E2E_CRC_XOROUT);
}

static uint8_t frame_crc(const can_frame_t *f)
{
    uint8_t buf[9];
    buf[0] = (uint8_t)(f->id >> 8);
    buf[1] = (uint8_t)(f->id & 0xFFu);
    for (int i = 0; i < 7; i++) {
        buf[2 + i] = f->data[i];
    }
    return can_crc8(buf, sizeof buf);
}

void can_e2e_seal(can_frame_t *f, uint8_t status, uint8_t counter)
{
    f->data[CAN_E2E_STATUS_BYTE] = (uint8_t)(((status & 0x0Fu) << 4) | (counter & 0x0Fu));
    f->data[CAN_E2E_CRC_BYTE] = frame_crc(f);
}

bool can_e2e_check(const can_frame_t *f)
{
    return f->dlc == 8u && f->data[CAN_E2E_CRC_BYTE] == frame_crc(f);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint32_t get32(const uint8_t *p) { return get16(p) | ((uint32_t)get16(p + 2) << 16); }

static void start(can_frame_t *f, uint16_t id)
{
    f->id = id;
    f->dlc = 8u;
    for (int i = 0; i < 8; i++) {
        f->data[i] = 0u;
    }
}

void can_pack_acc_summary(can_frame_t *f, uint8_t node, const acc_summary_t *v)
{
    start(f, (uint16_t)(CAN_ID_ACC_SUMMARY_BASE + node));
    put16(&f->data[0], (uint16_t)v->ax);
    put16(&f->data[2], (uint16_t)v->ay);
    put16(&f->data[4], (uint16_t)v->az);
}

void can_pack_acc_vib(can_frame_t *f, uint8_t node, const acc_vib_t *v)
{
    start(f, (uint16_t)(CAN_ID_ACC_VIB_BASE + node));
    put16(&f->data[0], v->rms_dmg);
    put16(&f->data[2], v->peak_mg);
    put16(&f->data[4], v->samples);
}

void can_pack_env(can_frame_t *f, uint8_t node, const env_frame_t *v)
{
    start(f, (uint16_t)(CAN_ID_ENV_BASE + node));
    put16(&f->data[0], (uint16_t)v->temp_cdeg);
    put16(&f->data[2], v->rh_cpct);
    put16(&f->data[4], v->press_2pa);
}

void can_pack_node_status(can_frame_t *f, uint8_t node, const node_status_t *v)
{
    start(f, (uint16_t)(CAN_ID_NODE_STATUS_BASE + node));
    f->data[0] = v->state;
    f->data[1] = (uint8_t)((v->active_slot & 1u) | (v->trial ? 2u : 0u) | (v->confirmed ? 4u : 0u) |
                           ((v->reset_cause & 0x1Fu) << 3));
    put16(&f->data[2], v->uptime_min);
    f->data[4] = v->busoff;
    f->data[5] = (uint8_t)(v->degraded & 0x0Fu);
}

void can_pack_timing_stats(can_frame_t *f, uint8_t node, const timing_stats_t *v)
{
    start(f, (uint16_t)(CAN_ID_TIMING_STATS_BASE + node));
    f->data[0] = v->cpu_half_pct;
    f->data[1] = v->min_stack_margin_pct;
    f->data[2] = v->min_margin_task;
    f->data[3] = v->misses;
    f->data[4] = v->overruns;
    f->data[5] = v->acc_worst_pct_d;
}

void can_pack_node_fault(can_frame_t *f, uint8_t node, const node_fault_t *v)
{
    start(f, (uint16_t)(CAN_ID_NODE_FAULT_BASE + node));
    f->data[0] = v->fault_class;
    f->data[1] = v->task_id;
    put32(&f->data[2], v->pc);
}

void can_pack_gw_heartbeat(can_frame_t *f, const gw_heartbeat_t *v)
{
    start(f, (uint16_t)CAN_ID_GW_HEARTBEAT);
    put32(&f->data[0], v->time_s);
    f->data[4] = v->state; /* byte 5 is unused and sent as 0 */
}

void can_unpack_acc_summary(const can_frame_t *f, acc_summary_t *v)
{
    v->ax = (int16_t)get16(&f->data[0]);
    v->ay = (int16_t)get16(&f->data[2]);
    v->az = (int16_t)get16(&f->data[4]);
}

void can_unpack_acc_vib(const can_frame_t *f, acc_vib_t *v)
{
    v->rms_dmg = get16(&f->data[0]);
    v->peak_mg = get16(&f->data[2]);
    v->samples = get16(&f->data[4]);
}

void can_unpack_env(const can_frame_t *f, env_frame_t *v)
{
    v->temp_cdeg = (int16_t)get16(&f->data[0]);
    v->rh_cpct = get16(&f->data[2]);
    v->press_2pa = get16(&f->data[4]);
}

void can_unpack_node_status(const can_frame_t *f, node_status_t *v)
{
    v->state = f->data[0];
    v->active_slot = f->data[1] & 1u;
    v->trial = (f->data[1] & 2u) != 0u;
    v->confirmed = (f->data[1] & 4u) != 0u;
    v->reset_cause = (uint8_t)(f->data[1] >> 3);
    v->uptime_min = get16(&f->data[2]);
    v->busoff = f->data[4];
    v->degraded = f->data[5];
}

void can_unpack_timing_stats(const can_frame_t *f, timing_stats_t *v)
{
    v->cpu_half_pct = f->data[0];
    v->min_stack_margin_pct = f->data[1];
    v->min_margin_task = f->data[2];
    v->misses = f->data[3];
    v->overruns = f->data[4];
    v->acc_worst_pct_d = f->data[5];
}

void can_unpack_node_fault(const can_frame_t *f, node_fault_t *v)
{
    v->fault_class = f->data[0];
    v->task_id = f->data[1];
    v->pc = get32(&f->data[2]);
}

bool can_unpack_gw_heartbeat(const can_frame_t *f, gw_heartbeat_t *v)
{
    if (f->id != CAN_ID_GW_HEARTBEAT || !can_e2e_check(f)) {
        return false;
    }
    v->time_s = get32(&f->data[0]);
    v->state = f->data[4];
    return true;
}
