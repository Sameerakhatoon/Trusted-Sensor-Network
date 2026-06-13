/* SPDX-License-Identifier: Apache-2.0 */
/*
 * DID 0xFD23, a node's last crash record (repo 3 uds-application.md; layouts
 * as in repo 3's tools/crash/crashdec.py):
 *
 *   u8 version, u8 flags (bit 0 valid, bit 1 already read in this boot),
 *   u16 LE length L of repo 1's bm_crash_record_v1 bytes that follow,
 *   L record bytes, then repo 3's 128-byte RTOS extension.
 *
 * Version 2 (repo 3): L = 416, the whole record (548 bytes in all).
 * Version 1 (repo 3 to): L = 124, the record truncated to
 * the 256-byte DID cap. With no record: <version> <flags> 00 00, no more.
 * The layouts are told apart by the version byte.
 */
#ifndef GW_CRASHREC_H
#define GW_CRASHREC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "json.h"

#define CRASHREC_FULL 416u  /* repo 1 bm_crash_record_v1 */
#define CRASHREC_EXT 128u   /* repo 3 RTOS extension */

struct crash_record {
	uint8_t version;
	bool valid;
	bool acknowledged;      /* flags bit 1: read before in this boot */
	uint16_t record_len;    /* L */
	/* present when record_len >= 28 */
	uint16_t reason;
	uint16_t rec_flags;
	/* present when record_len >= 96: r0 r1 r2 r3 r12 lr pc xpsr */
	bool have_regs;
	uint32_t regs[8];
	/* present when record_len >= 124 */
	bool have_fault;
	uint32_t cfsr, hfsr, mmfar, bfar, afsr, shcsr, icsr;
	/* present only in the whole record (version 2) */
	bool have_full;
	uint32_t assert_pc, assert_lr, assert_line;
	bool have_task;         /* the context was written by repo 3's fault hook */
	char task[13];
	uint8_t trace_id, task_index, vectactive;
	uint32_t stack_base;
	uint16_t stack_len;
	bool have_ext;          /* the 128-byte extension followed the record */
};

/* 0, or -EBADMSG for an unknown version, a short header or a record shorter
 * than its L. */
int crashrec_parse(const uint8_t *d, size_t n, struct crash_record *o);
const char *crashrec_reason_name(uint16_t reason);
void crashrec_json(struct jbuf *b, const struct crash_record *c);

#endif /* GW_CRASHREC_H */
