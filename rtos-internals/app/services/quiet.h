/*
 * quiet.h - quiet mode (FW-PWR-05), RoutineControl 0xFF02, application only
 * (shared contract 00-index.md). Pure: the request and result formats and
 * the sleep loop's decisions; the node's side (pausing sampling, Stop, the
 * wake) is in tasks.c and node_hal.c. Host tested (test_quiet).
 *
 *   31 01 FF02 <timeout s, u16 big-endian>   start; 0 means until woken
 *     -> 71 01 FF02 00                        accepted; the node enters quiet
 *                                             after the response is on the bus
 *   31 02 FF02                                stop: cancels a start that has
 *     -> 71 02 FF02 <state>                   not been entered yet
 *   31 03 FF02                                results
 *     -> 71 03 FF02 <state> <last wake> <last quiet s, u16 big-endian>
 *
 * In quiet mode the node pauses sampling, sends NODE_STATUS QUIET, and sleeps
 * in Stop until a CAN frame (the first one is lost), motion on the
 * accelerometer's INT2, console input or the timeout. Kernel time pauses
 * meanwhile; the RTC keeps wall time.
 */
#ifndef QUIET_H
#define QUIET_H

#include <stdbool.h>
#include <stdint.h>

typedef enum { QUIET_STATE_AWAKE = 0, QUIET_STATE_REQUESTED = 1 } quiet_state_t;

typedef enum {
    QUIET_WAKE_NONE = 0,
    QUIET_WAKE_CAN = 1,
    QUIET_WAKE_MOTION = 2,
    QUIET_WAKE_TIMEOUT = 3,
    QUIET_WAKE_UART = 4,
    QUIET_WAKE_ERROR = 5, /* Stop could not be entered */
} quiet_wake_t;

/* Longest Stop between IWDG kicks: the IWDG runs in Stop on the F407 and
 * times out after 5.5 s at the fastest LSI. */
#define QUIET_CHUNK_MS 2000u

typedef struct {
    quiet_state_t state;
    uint16_t timeout_s;   /* of the pending request */
    quiet_wake_t last_wake;
    uint32_t last_ms;     /* how long the last quiet period lasted */
} quiet_t;

/* The routine: sub 1 start, 2 stop, 3 results. Returns the number of status
 * bytes written to out, or a negative NRC. */
int quiet_routine(quiet_t *q, uint8_t sub, const uint8_t *opt, uint16_t n, uint8_t *out,
                  uint16_t cap);

/* True once, when a start is pending: the caller enters quiet now. */
bool quiet_take_request(quiet_t *q, uint16_t *timeout_s);

/* The sleep loop. Before each Stop: how long to sleep, or 0 when the timeout
 * has run out (timeout_s 0: never). */
uint32_t quiet_next_chunk(uint16_t timeout_s, uint32_t slept_ms);

/* Bits of the wake sources that end quiet mode, as the HAL reports them. */
#define QUIET_SRC_RTC    (1u << 0)
#define QUIET_SRC_MOTION (1u << 1)
#define QUIET_SRC_UART   (1u << 2)
#define QUIET_SRC_CAN    (1u << 5)
/* What a Stop's wake sources mean: QUIET_WAKE_NONE for the RTC alone (sleep
 * on), otherwise the reason quiet ends. */
quiet_wake_t quiet_wake_reason(uint32_t sources);

/* Record the end of a quiet period. */
void quiet_done(quiet_t *q, quiet_wake_t why, uint32_t ms);

#endif /* QUIET_H */
