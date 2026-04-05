/*
 * crash_ext.h - the 128-byte RTOS extension appended to repo 1's crash
 * record (spec 6.25, FW-FLT-02). Filled by a callback that only reads
 * memory: the static task table (ADR-007), never the kernel's lists.
 *
 * Layout (little-endian):
 *   0  'R' 'X'  magic          2  version (1)       3  fault class
 *   4  handler mode (1) or thread (0)               5  current task trace ID
 *   6  current task name, 12 bytes, NUL padded
 *  18  EXC_RETURN u32      22  stack low u32       26  stack high u32
 *  30  SP at the fault u32 34  free words at the high-water mark u16
 *  36  task count N (<= 22)
 *  37  N x 4 bytes: trace ID, state, priority, stack margin percent
 * 126  CRC-16/CCITT-FALSE over bytes 0..125
 */
#ifndef CRASH_EXT_H
#define CRASH_EXT_H

#include <stdbool.h>
#include <stdint.h>

#define CRASH_EXT_SIZE      128u
#define CRASH_EXT_MAX_TASKS 22u

typedef struct {
    uint8_t trace_id, state, prio, margin_pct;
} crash_task_t;

typedef struct {
    uint8_t fault_class; /* fault_class_t from can_ids.h */
    bool handler_mode;
    uint8_t cur_trace;
    char cur_name[12];
    uint32_t exc_return, stack_lo, stack_hi, sp;
    uint16_t hwm_words;
    uint8_t ntasks;
    crash_task_t tasks[CRASH_EXT_MAX_TASKS];
} crash_ext_t;

void crash_ext_encode(const crash_ext_t *x, uint8_t out[CRASH_EXT_SIZE]);
bool crash_ext_decode(const uint8_t in[CRASH_EXT_SIZE], crash_ext_t *x);

/* DID 0xFD23 (docs/can/uds-application.md), layout version 2: u8 version 2,
 * u8 flags (bit 0 valid, bit 1 already read once), u16 LE length L, L bytes
 * of repo 1's crash record (all 416 bytes of bm_crash_record_v1), then the
 * 128-byte extension: 548 bytes. With no valid record: 02 <flags> 00 00 and
 * nothing more. Version 1 carried only the record's first 124 bytes to fit
 * 256; ReadDataByIdentifier over ISO-TP carries up to 4095. Returns the
 * length, or -1 when cap is too small. */
#define CRASH_DID_VERSION  2u
#define CRASH_DID_BASE_LEN 416u /* sizeof(bm_crash_record_v1), repo 1 */
int crash_did_fd23(const uint8_t *record, const uint8_t ext[CRASH_EXT_SIZE], bool read_before,
                   uint8_t *out, uint16_t cap);

#endif
