/* crash_ext.c - encode and decode the RTOS crash extension (see the header). */
#include "crash_ext.h"

#include <string.h>

#include "evlog.h"

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void crash_ext_encode(const crash_ext_t *x, uint8_t o[CRASH_EXT_SIZE])
{
    memset(o, 0, CRASH_EXT_SIZE);
    o[0] = 'R';
    o[1] = 'X';
    o[2] = 1u;
    o[3] = x->fault_class;
    o[4] = x->handler_mode ? 1u : 0u;
    o[5] = x->cur_trace;
    for (int i = 0; i < 12 && x->cur_name[i] != '\0'; i++) {
        o[6 + i] = (uint8_t)x->cur_name[i];
    }
    put32(&o[18], x->exc_return);
    put32(&o[22], x->stack_lo);
    put32(&o[26], x->stack_hi);
    put32(&o[30], x->sp);
    o[34] = (uint8_t)x->hwm_words;
    o[35] = (uint8_t)(x->hwm_words >> 8);
    uint8_t n = x->ntasks <= CRASH_EXT_MAX_TASKS ? x->ntasks : (uint8_t)CRASH_EXT_MAX_TASKS;
    o[36] = n;
    for (uint8_t i = 0; i < n; i++) {
        o[37 + 4 * i] = x->tasks[i].trace_id;
        o[38 + 4 * i] = x->tasks[i].state;
        o[39 + 4 * i] = x->tasks[i].prio;
        o[40 + 4 * i] = x->tasks[i].margin_pct;
    }
    uint16_t c = evlog_crc16(o, 126);
    o[126] = (uint8_t)(c >> 8);
    o[127] = (uint8_t)c;
}

bool crash_ext_decode(const uint8_t in[CRASH_EXT_SIZE], crash_ext_t *x)
{
    if (in[0] != 'R' || in[1] != 'X' || in[2] != 1u) {
        return false;
    }
    if (evlog_crc16(in, 126) != (uint16_t)((in[126] << 8) | in[127])) {
        return false;
    }
    memset(x, 0, sizeof *x);
    x->fault_class = in[3];
    x->handler_mode = in[4] != 0u;
    x->cur_trace = in[5];
    memcpy(x->cur_name, &in[6], 12);
    x->exc_return = get32(&in[18]);
    x->stack_lo = get32(&in[22]);
    x->stack_hi = get32(&in[26]);
    x->sp = get32(&in[30]);
    x->hwm_words = (uint16_t)(in[34] | (in[35] << 8));
    x->ntasks = in[36] <= CRASH_EXT_MAX_TASKS ? in[36] : (uint8_t)CRASH_EXT_MAX_TASKS;
    for (uint8_t i = 0; i < x->ntasks; i++) {
        x->tasks[i] =
            (crash_task_t){in[37 + 4 * i], in[38 + 4 * i], in[39 + 4 * i], in[40 + 4 * i]};
    }
    return true;
}

int crash_did_fd23(const uint8_t *record, const uint8_t ext[CRASH_EXT_SIZE], bool read_before,
                   uint8_t *out, uint16_t cap)
{
    if (cap < 4u) {
        return -1;
    }
    out[0] = CRASH_DID_VERSION;
    out[1] = (uint8_t)((record != NULL ? 1u : 0u) | (read_before ? 2u : 0u));
    if (record == NULL) {
        out[2] = 0;
        out[3] = 0;
        return 4;
    }
    if (cap < 4u + CRASH_DID_BASE_LEN + CRASH_EXT_SIZE) {
        return -1;
    }
    out[2] = (uint8_t)CRASH_DID_BASE_LEN;
    out[3] = (uint8_t)(CRASH_DID_BASE_LEN >> 8);
    memcpy(&out[4], record, CRASH_DID_BASE_LEN);
    memcpy(&out[4 + CRASH_DID_BASE_LEN], ext, CRASH_EXT_SIZE);
    return (int)(4u + CRASH_DID_BASE_LEN + CRASH_EXT_SIZE);
}
