/* quiet.c - see quiet.h. */
#include "quiet.h"

#include "can_ids.h"

int quiet_routine(quiet_t *q, uint8_t sub, const uint8_t *opt, uint16_t n, uint8_t *out,
                  uint16_t cap)
{
    if (sub == 0x01u) {
        if (n != 2u) {
            return -(int)UDS_NRC_INCORRECT_LENGTH;
        }
        if (cap < 1u) {
            return -(int)UDS_NRC_GENERAL_REJECT;
        }
        q->timeout_s = (uint16_t)((opt[0] << 8) | opt[1]);
        q->state = QUIET_STATE_REQUESTED;
        out[0] = 0x00u; /* accepted */
        return 1;
    }
    if (sub == 0x02u) {
        if (n != 0u) {
            return -(int)UDS_NRC_INCORRECT_LENGTH;
        }
        if (cap < 1u) {
            return -(int)UDS_NRC_GENERAL_REJECT;
        }
        q->state = QUIET_STATE_AWAKE;
        out[0] = (uint8_t)q->state;
        return 1;
    }
    if (sub == 0x03u) {
        if (n != 0u) {
            return -(int)UDS_NRC_INCORRECT_LENGTH;
        }
        if (cap < 4u) {
            return -(int)UDS_NRC_GENERAL_REJECT;
        }
        uint32_t s = q->last_ms / 1000u;
        if (s > 0xFFFFu) {
            s = 0xFFFFu;
        }
        out[0] = (uint8_t)q->state;
        out[1] = (uint8_t)q->last_wake;
        out[2] = (uint8_t)(s >> 8);
        out[3] = (uint8_t)s;
        return 4;
    }
    return -(int)UDS_NRC_SUBFUNCTION_NOT_SUPPORTED;
}

bool quiet_take_request(quiet_t *q, uint16_t *timeout_s)
{
    if (q->state != QUIET_STATE_REQUESTED) {
        return false;
    }
    q->state = QUIET_STATE_AWAKE;
    *timeout_s = q->timeout_s;
    return true;
}

uint32_t quiet_next_chunk(uint16_t timeout_s, uint32_t slept_ms)
{
    if (timeout_s == 0u) {
        return QUIET_CHUNK_MS;
    }
    uint32_t total = (uint32_t)timeout_s * 1000u;
    if (slept_ms >= total) {
        return 0u;
    }
    uint32_t left = total - slept_ms;
    return left < QUIET_CHUNK_MS ? left : QUIET_CHUNK_MS;
}

quiet_wake_t quiet_wake_reason(uint32_t sources)
{
    if ((sources & QUIET_SRC_CAN) != 0u) {
        return QUIET_WAKE_CAN;
    }
    if ((sources & QUIET_SRC_MOTION) != 0u) {
        return QUIET_WAKE_MOTION;
    }
    if ((sources & QUIET_SRC_UART) != 0u) {
        return QUIET_WAKE_UART;
    }
    return QUIET_WAKE_NONE; /* the RTC alone, or nothing: sleep on */
}

void quiet_done(quiet_t *q, quiet_wake_t why, uint32_t ms)
{
    q->last_wake = why;
    q->last_ms = ms;
}
