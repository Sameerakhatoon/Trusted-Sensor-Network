/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Framed binary protocol over the UART (section 6.10).
 *
 * Wire format: COBS(header || body || CRC-32) followed by one 0x00.
 *   header  version (1, value 1), type, seq, flags          4 bytes
 *   body    0 to 256 bytes
 *   crc     CRC-32/ISO-HDLC over header and body, little-endian
 *
 * Every host request gets exactly one response with the same seq whose first
 * body byte is the status (a bm_err_t as int8). Device-originated frames (LOG,
 * EVENT) use seq 0 and the UNSOLICITED flag. The decoder resynchronises at
 * the next 0x00 after any error and counts each class of error.
 *
 * The command table is data: type, minimum body length, handler and a
 * release flag. Release images build the table without test-only entries
 * (ADR-012, BM-PROTO-07).
 */
#ifndef BM_PROTO_H
#define BM_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_cobs.h"
#include "bm_crc32.h"
#include "bm_err.h"
#include "bm_ring.h"

#define BM_PROTO_VERSION 1U
#define BM_PROTO_HDR_LEN 4U
#define BM_PROTO_MAX_BODY 256U
#define BM_PROTO_CRC_LEN 4U
#define BM_PROTO_MAX_RAW (BM_PROTO_HDR_LEN + BM_PROTO_MAX_BODY + BM_PROTO_CRC_LEN)
#define BM_PROTO_MAX_WIRE (BM_PROTO_MAX_RAW + ((BM_PROTO_MAX_RAW + 253U) / 254U) + 1U)
_Static_assert(BM_PROTO_MAX_RAW == 264U, "4 header + 256 body + 4 CRC");
_Static_assert(BM_PROTO_MAX_WIRE == 264U + 2U + 1U, "264 + ceil(264 / 254) + 1 (section 6.10)");
_Static_assert(BM_COBS_MAX_ENCODED(BM_PROTO_MAX_RAW) + 1U == BM_PROTO_MAX_WIRE, "COBS bound plus delimiter");

#define BM_PROTO_FLAG_UNSOLICITED 0x01U
#define BM_PROTO_FLAG_RESPONSE 0x02U

/* Frame types (section 6.10 table). 0x40 to 0x5F are reserved for repo 2. */
enum {
    BM_PT_PING = 0x01,
    BM_PT_GET_INFO = 0x02,
    BM_PT_RESET = 0x03,
    BM_PT_LOG = 0x04,
    BM_PT_GET_CRASH = 0x05,
    BM_PT_CLEAR_CRASH = 0x06,
    BM_PT_GPIO_SET = 0x10,
    BM_PT_GPIO_GET = 0x11,
    BM_PT_I2C_XFER = 0x12,
    BM_PT_SPI_XFER = 0x13,
    BM_PT_CAN_SEND = 0x14,
    BM_PT_CAN_EVENT = 0x15,
    BM_PT_ADC_READ = 0x16,
    BM_PT_FLASH_TEST = 0x17,
    BM_PT_PWM_SET = 0x18,
    BM_PT_IC_READ = 0x19,
    BM_PT_LOWPOWER = 0x1A,
    BM_PT_FAULT_INJECT = 0x20,
    BM_PT_TEST_RUN = 0x21,
    BM_PT_STATS = 0x22,
    BM_PT_REPO2_FIRST = 0x40,
    BM_PT_REPO2_LAST = 0x5F,
};

typedef struct {
    uint8_t version;
    uint8_t type;
    uint8_t seq;
    uint8_t flags;
} bm_proto_hdr_t;

struct bm_proto;

/* A handler writes its reply (after the status byte) into resp, sets
 * *resp_len, and returns the status. resp holds BM_PROTO_MAX_BODY - 1 bytes. */
typedef bm_err_t (*bm_proto_handler_t)(struct bm_proto *p, const bm_proto_hdr_t *hdr, const uint8_t *body,
                                       size_t len, uint8_t *resp, size_t *resp_len);

typedef struct {
    uint8_t type;
    uint8_t min_len;
    bool release_ok; /* kept in release images (ADR-012) */
    bm_proto_handler_t handler;
} bm_proto_cmd_t;

/* Transport: write bytes, return how many were accepted. */
typedef size_t (*bm_proto_write_t)(const void *data, size_t len);

typedef struct {
    uint32_t frames_ok;
    uint32_t crc_errors;
    uint32_t cobs_errors;
    uint32_t oversize;
    uint32_t bad_version;
    uint32_t too_short;
    uint32_t unknown_type;
    uint32_t rx_overflow;
    uint32_t tx_dropped;
    uint32_t responses;
} bm_proto_stats_t;

#define BM_PROTO_RX_RING 1024U

typedef struct bm_proto {
    bm_ring_t rx;
    uint8_t rx_mem[BM_PROTO_RX_RING];
    uint8_t acc[BM_PROTO_MAX_WIRE]; /* bytes of the frame being collected */
    size_t acc_len;
    bool acc_overflow;
    uint8_t raw[BM_PROTO_MAX_RAW];
    uint8_t wire[BM_PROTO_MAX_WIRE];
    uint8_t resp[BM_PROTO_MAX_BODY];
    const bm_proto_cmd_t *cmds;
    size_t n_cmds;
    bm_proto_write_t write;
    bm_proto_stats_t stats;
} bm_proto_t;

void bm_proto_init(bm_proto_t *p, const bm_proto_cmd_t *cmds, size_t n_cmds, bm_proto_write_t write);
/* Interrupt-safe: queue received bytes (single producer). */
void bm_proto_rx_bytes(bm_proto_t *p, const uint8_t *data, size_t len);
/* Main loop: parse complete frames and run their handlers. */
void bm_proto_poll(bm_proto_t *p);
/* Send a frame. Safe from interrupt context: encoding happens in a critical
 * section on a shared buffer. */
bm_err_t bm_proto_send(bm_proto_t *p, uint8_t type, uint8_t seq, uint8_t flags, const void *body, size_t len);

/* Pure frame helpers, used by the decoder and by host tests. */
size_t bm_proto_build(uint8_t type, uint8_t seq, uint8_t flags, const void *body, size_t len, uint8_t *raw,
                      size_t cap);
/* Validate a decoded raw frame: version, length, CRC. Fills hdr, body, len. */
bm_err_t bm_proto_check(const uint8_t *raw, size_t raw_len, bm_proto_hdr_t *hdr, const uint8_t **body,
                        size_t *body_len);

/* Little-endian helpers for handlers. */
static inline void bm_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline uint32_t bm_get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void bm_put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline uint16_t bm_get_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

#endif /* BM_PROTO_H */
