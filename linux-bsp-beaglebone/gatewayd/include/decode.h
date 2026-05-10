/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Table-driven signal extraction and the contract's E2E checks
 * (GW-TEL-01 to GW-TEL-03).
 */
#ifndef GW_DECODE_H
#define GW_DECODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "can_table.h"

/* Raw value of one signal. Intel: start_bit is the least significant bit,
 * numbered byte * 8 + bit. Motorola: start_bit is the most significant bit
 * in the DBC "sawtooth" numbering (bit 7 of byte 0 is 7, then 6 ... 0,
 * then bit 7 of byte 1 is 15). Signed values are sign-extended. Returns 0
 * for a signal that does not fit in 8 bytes or has length 0 or > 32. */
int64_t extract_bits(const uint8_t data[8], uint16_t start_bit, uint8_t len, enum sig_order order,
		     bool is_signed);

/* Inverse of extract_bits, for the gateway's own frames and for tests. */
void insert_bits(uint8_t data[8], uint16_t start_bit, uint8_t len, enum sig_order order,
		 uint64_t raw);

/* CRC-8 of the E2E profile (poly 0x1D, init 0xFF, xorout 0xFF, not
 * reflected) over the 11-bit identifier as two bytes, high byte first,
 * then data[0 .. crc_byte - 1]. */
uint8_t e2e_crc8(uint32_t can_id, const uint8_t *data, size_t n);
uint8_t crc8_j1850(const uint8_t *p, size_t n);

/* Physical values of every signal of def in f, in table order.
 * A field holding the contract's "not available" value decodes to NaN.
 * Returns the number written, or a negative errno-style code:
 *   -EBADMSG  wrong DLC for this identifier (GW-TEL-02)
 *   -ENOSPC   out_cap too small */
struct gw_frame {
	uint32_t can_id;
	uint8_t dlc;
	uint8_t data[8];
};
int decode_frame(const struct can_msg_def *def, const struct gw_frame *f, double *out_values,
		 size_t out_cap);

/* E2E state per (message, node): the 4-bit rolling counter. */
enum e2e_result {
	E2E_OK = 0,
	E2E_FIRST,    /* first frame seen: counter accepted as the baseline */
	E2E_REPEATED, /* same counter as last time */
	E2E_SKIPPED,  /* counter jumped: frames were lost */
	E2E_BAD_CRC,
};
struct e2e_state {
	bool valid;
	uint8_t last_counter;
};
enum e2e_result e2e_check(struct e2e_state *st, const struct gw_frame *f);

/* Build one E2E-protected frame for the gateway's own messages: fills the
 * counter, status nibble and CRC. */
void e2e_seal(struct gw_frame *f, uint8_t status_nibble, uint8_t counter);

#endif /* GW_DECODE_H */
