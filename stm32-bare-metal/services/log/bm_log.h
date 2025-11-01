/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Tokenized logging (section 6.27).
 *
 *   BM_LOG(BM_LOG_INFO, "adc vdda=%d mV temp=%d", vdda, t10);
 *
 * The format string, level, file and line are stored as one string in the
 * .logfmt section, which the linker script places at address 0 with the INFO
 * type: it exists only in the ELF, never in flash. The token sent on the wire
 * is the string's address, which for that section is its offset. Arguments are
 * zig-zag varints for integers and length-prefixed bytes for strings (at most
 * 32 bytes). Floats are not supported: use integers in fixed units.
 *
 * Records go out as LOG frames (type 0x04, seq 0, unsolicited), into a ring in
 * the backup SRAM log area so the last records survive a crash and reset, and
 * optionally to ITM stimulus port 1 (SWO), COBS-encoded and followed by a
 * 0x00 delimiter like the UART frames (BM-LOG-07). Logging from an interrupt is
 * allowed and never waits: a full TX ring drops the record and counts it.
 *
 * Tokens change between builds, so the host decoder refuses an ELF whose GNU
 * build ID does not match the device's (BM-LOG-04).
 */
#ifndef BM_LOG_H
#define BM_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_LOG_ERROR 0
#define BM_LOG_WARN  1
#define BM_LOG_INFO  2
#define BM_LOG_DEBUG 3

#ifndef BM_LOG_LEVEL
#define BM_LOG_LEVEL BM_LOG_INFO
#endif
#ifndef BM_LOG_MODULE
#define BM_LOG_MODULE 0
#endif
#define BM_LOG_MODULES    8U
#define BM_LOG_MAX_ARGS   6U
#define BM_LOG_MAX_STR    32U
#define BM_LOG_MAX_RECORD 60U

typedef enum { BM_LOG_ARG_INT = 0, BM_LOG_ARG_STR = 1 } bm_log_arg_type_t;

typedef struct {
    bm_log_arg_type_t type;
    int32_t i;
    const char *s;
} bm_log_arg_t;

static inline bm_log_arg_t bm_log_arg_i(int32_t v)
{
    const bm_log_arg_t a = {BM_LOG_ARG_INT, v, (const char *)0};
    return a;
}

static inline bm_log_arg_t bm_log_arg_u(uint32_t v)
{
    const bm_log_arg_t a = {BM_LOG_ARG_INT, (int32_t)v, (const char *)0};
    return a;
}

static inline bm_log_arg_t bm_log_arg_s(const char *v)
{
    const bm_log_arg_t a = {BM_LOG_ARG_STR, 0, v};
    return a;
}

#define BM_LA(x)                                                                                                       \
    _Generic((x), char *: bm_log_arg_s, const char *: bm_log_arg_s, uint32_t: bm_log_arg_u, default: bm_log_arg_i)(x)

#define BM_LOG_STR2(x) #x
#define BM_LOG_STR(x)  BM_LOG_STR2(x)
/* Record in .logfmt: "<level>\x1f<file>\x1f<line>\x1f<format>". */
#define BM_LOG_FMT_DEF(level, fmt)                                                                                     \
    static const char _bm_logfmt[] __attribute__((section(".logfmt"))) =                                               \
        BM_LOG_STR(level) "\x1f" __FILE__ "\x1f" BM_LOG_STR(__LINE__) "\x1f" fmt

void bm_log_emit(uint8_t level, uint8_t module, uint32_t token, const bm_log_arg_t *args, uint32_t nargs);

#define BM_LOG_NARG_(_1, _2, _3, _4, _5, _6, _7, N, ...) N
#define BM_LOG_NARG(...)                                 BM_LOG_NARG_(__VA_ARGS__, 7, 6, 5, 4, 3, 2, 1, 0)
#define BM_LOG_CAT2(a, b)                                a##b
#define BM_LOG_CAT(a, b)                                 BM_LOG_CAT2(a, b)

#define BM_LOG_ARGS_1(f)
#define BM_LOG_ARGS_2(f, a)                BM_LA(a)
#define BM_LOG_ARGS_3(f, a, b)             BM_LA(a), BM_LA(b)
#define BM_LOG_ARGS_4(f, a, b, c)          BM_LA(a), BM_LA(b), BM_LA(c)
#define BM_LOG_ARGS_5(f, a, b, c, d)       BM_LA(a), BM_LA(b), BM_LA(c), BM_LA(d)
#define BM_LOG_ARGS_6(f, a, b, c, d, e)    BM_LA(a), BM_LA(b), BM_LA(c), BM_LA(d), BM_LA(e)
#define BM_LOG_ARGS_7(f, a, b, c, d, e, g) BM_LA(a), BM_LA(b), BM_LA(c), BM_LA(d), BM_LA(e), BM_LA(g)
#define BM_LOG_FIRST_(f, ...)              f
#define BM_LOG_FIRST(...)                  BM_LOG_FIRST_(__VA_ARGS__, 0)

/* BM_LOG(level, format, args...): up to six arguments. Calls below the
 * compile-time BM_LOG_LEVEL are removed entirely (BM-LOG-05). */
#define BM_LOG(level, ...)                                                                                             \
    do {                                                                                                               \
        if ((level) <= BM_LOG_LEVEL) {                                                                                 \
            BM_LOG_FMT_DEF(level, BM_LOG_FIRST(__VA_ARGS__));                                                          \
            const bm_log_arg_t _bm_args[BM_LOG_NARG(__VA_ARGS__)] = {                                                  \
                bm_log_arg_i(0), BM_LOG_CAT(BM_LOG_ARGS_, BM_LOG_NARG(__VA_ARGS__))(__VA_ARGS__)};                     \
            bm_log_emit((uint8_t)(level), (uint8_t)BM_LOG_MODULE, (uint32_t)(uintptr_t)_bm_logfmt, &_bm_args[1],       \
                        (uint32_t)BM_LOG_NARG(__VA_ARGS__) - 1U);                                                      \
        }                                                                                                              \
    } while (0)

/* Pure encoders, host tested (UT-LOG-02). */
size_t bm_log_put_varint(uint8_t *out, uint32_t v);
size_t bm_log_get_varint(const uint8_t *in, size_t len, uint32_t *v);
static inline uint32_t bm_log_zigzag(int32_t v)
{
    /* (v << 1) ^ (v >> 31) without shifting a signed value. */
    return ((uint32_t)v << 1) ^ ((v < 0) ? 0xFFFFFFFFUL : 0UL);
}
static inline int32_t bm_log_unzigzag(uint32_t v)
{
    return (int32_t)(v >> 1) ^ -(int32_t)(v & 1U);
}
/* Encode one record: level, module, token, argument count, arguments.
 * Returns the length, or 0 if it does not fit in cap. */
size_t bm_log_encode(uint8_t level, uint8_t module, uint32_t token, const bm_log_arg_t *args, uint32_t nargs,
                     uint8_t *out, size_t cap);

/* Sinks. */
typedef bm_err_t (*bm_log_frame_sink_t)(const uint8_t *record, size_t len);
void bm_log_init(bm_log_frame_sink_t frame_sink, void *bkpsram_log_area, size_t area_len);
void bm_log_set_level(uint8_t module, uint8_t level);
uint8_t bm_log_get_level(uint8_t module);
void bm_log_enable_itm(bool enable);

typedef struct {
    uint32_t emitted;
    uint32_t dropped;
    uint32_t filtered;
    uint32_t ring_records;
} bm_log_stats_t;
void bm_log_get_stats(bm_log_stats_t *out);
/* Make sure every record written so far has reached the backup SRAM ring
 * (each slot carries its own sequence number and CRC, so only the write
 * buffer needs draining). Safe from an interrupt (BM-RST-03). */
void bm_log_flush(void);

/* Backup SRAM ring: 31 slots of 64 bytes after a 16-byte area header. Each
 * slot carries a sequence number, a length and a CRC-8, so a record torn by a
 * crash is skipped on replay (section 6.27 failure modes). */
#define BM_LOG_RING_MAGIC 0x52474F4CUL /* "LOGR" */
#define BM_LOG_SLOT_SIZE  64U
typedef struct {
    uint16_t seq;
    uint8_t len;
    uint8_t crc8;
    uint8_t data[BM_LOG_SLOT_SIZE - 4U];
} bm_log_slot_t;
/* Replay valid records oldest first; returns how many were passed to cb. */
typedef void (*bm_log_replay_cb_t)(const uint8_t *record, size_t len, void *ctx);
uint32_t bm_log_replay(const void *area, size_t area_len, bm_log_replay_cb_t cb, void *ctx);

/* Test hook, absent from release builds (HIL-LOG-01): write a slot header
 * at the ring head (next sequence number, a length) with no matching body,
 * as an append cut short by a reset can leave it, and advance the head.
 * Replay must skip it on its CRC-8. */
#if !defined(BM_RELEASE) || !BM_RELEASE
void bm_log_test_tear(void);
#endif

#endif /* BM_LOG_H */
