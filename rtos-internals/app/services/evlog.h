/*
 * evlog.h - tokenized, lock-free event log (spec 6.23).
 *
 * Record (FW-LOG-01, 16 bytes): u32 timestamp ms, u16 event ID, u8 level,
 * u8 task trace ID, u32 arg0, u32 arg1. Producers reserve a slot with one
 * atomic fetch-add on the write index (LDREX/STREX on the Cortex-M4) and
 * never call the kernel, so tasks and ISRs can log (FW-LOG-02). Each slot
 * carries the sequence number it was written for; the reader takes a slot
 * only when its sequence matches, so a reservation that a preempting writer
 * overtook is not read half written. The ring lives in .noinit (backup SRAM
 * on the board) and is recovered after a warm reset when its header magic
 * and CRC-32 check out (FW-LOG-03).
 */
#ifndef EVLOG_H
#define EVLOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EVLOG_RECORDS 256u
#define EVLOG_MAGIC   0x4C4F4731u /* "LOG1" */

typedef struct {
    uint32_t ts_ms;
    uint16_t id;
    uint8_t level;
    uint8_t task;
    uint32_t arg0;
    uint32_t arg1;
} evlog_rec_t;

typedef struct {
    uint32_t magic;
    volatile uint32_t wr;                 /* next sequence to reserve */
    uint32_t hdr_crc;                     /* CRC-32 of magic and rd */
    uint32_t rd;                          /* next sequence the logger will read */
    uint32_t dropped;                     /* records overwritten before they were read */
    volatile uint32_t seq[EVLOG_RECORDS]; /* sequence + 1 once a slot is complete */
    evlog_rec_t rec[EVLOG_RECORDS];
} evlog_ring_t;

typedef uint32_t (*evlog_crc32_fn)(const void *p, size_t n);
typedef uint32_t (*evlog_time_fn)(void);

/* Validate a ring that survived a reset; reinitialise it if it did not.
 * Returns true when old records were kept. */
bool evlog_attach(evlog_ring_t *r, evlog_crc32_fn crc, evlog_time_fn now);
void evlog_put(evlog_ring_t *r, uint16_t id, uint8_t level, uint8_t task, uint32_t a0, uint32_t a1);
/* Logger side: copy the next complete record. Returns false when none is
 * ready. Reports newly dropped records through *dropped. */
bool evlog_get(evlog_ring_t *r, evlog_rec_t *out, uint32_t *dropped);
/* Refresh the header CRC after the reader moved (logger task). */
void evlog_seal(evlog_ring_t *r);
/* The newest n records, oldest first, packed for DID 0xFD22. */
uint16_t evlog_tail(const evlog_ring_t *r, uint8_t *out, uint16_t cap);

/* COBS framing with a CRC-16/CCITT-FALSE trailer (FW-LOG-04). out needs
 * n + 2 + (n + 2) / 254 + 2 bytes; returns the frame length including the
 * 0x00 delimiter. */
size_t evlog_frame(const uint8_t *p, size_t n, uint8_t *out);
uint16_t evlog_crc16(const uint8_t *p, size_t n);
void evlog_pack(const evlog_rec_t *r, uint8_t out[16]);

#endif
