/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Signal extraction for Intel and Motorola layouts, and the E2E profile of
 * repo 3's CAN contract. No allocation, no recursion: the cost per frame is
 * bounded by the signal count of its definition.
 */
#include "decode.h"

#include <errno.h>
#include <math.h>
#include <string.h>

/* Bit position b (0..63) in "linear Intel" numbering: byte b / 8, bit b % 8. */
static unsigned int get_bit(const uint8_t data[8], unsigned int b)
{
	return (unsigned int)(data[b / 8u] >> (b % 8u)) & 1u;
}

static void set_bit(uint8_t data[8], unsigned int b, unsigned int v)
{
	uint8_t mask = (uint8_t)(1u << (b % 8u));

	if (v != 0u)
		data[b / 8u] = (uint8_t)(data[b / 8u] | mask);
	else
		data[b / 8u] = (uint8_t)(data[b / 8u] & (uint8_t)~mask);
}

/* Motorola: walk from the MSB (start_bit, sawtooth numbering) towards the
 * LSB. Moving to the next less significant bit decrements the bit number
 * within the byte, and from bit 0 jumps to bit 7 of the next byte. Returns
 * false if the walk leaves the 8-byte frame. */
static bool moto_next(unsigned int *b)
{
	if ((*b % 8u) == 0u) {
		*b += 15u;
		return *b < 64u;
	}
	(*b)--;
	return true;
}

static bool fits(uint16_t start_bit, uint8_t len, enum sig_order order)
{
	if (len == 0u || len > 32u || start_bit > 63u)
		return false;
	if (order == SIG_INTEL)
		return (unsigned int)start_bit + len <= 64u;
	{
		unsigned int b = start_bit;

		for (unsigned int i = 1; i < len; i++)
			if (!moto_next(&b))
				return false;
	}
	return true;
}

int64_t extract_bits(const uint8_t data[8], uint16_t start_bit, uint8_t len, enum sig_order order,
		     bool is_signed)
{
	uint64_t raw = 0;

	if (!fits(start_bit, len, order))
		return 0;
	if (order == SIG_INTEL) {
		for (unsigned int i = 0; i < len; i++)
			raw |= (uint64_t)get_bit(data, start_bit + i) << i;
	} else {
		unsigned int b = start_bit;

		for (unsigned int i = 0; i < len; i++) {
			raw = (raw << 1) | get_bit(data, b);
			if (i + 1u < len)
				(void)moto_next(&b);
		}
	}
	if (is_signed && len < 64u && ((raw >> (len - 1u)) & 1u) != 0u)
		raw |= ~((UINT64_C(1) << len) - 1u);
	return (int64_t)raw;
}

void insert_bits(uint8_t data[8], uint16_t start_bit, uint8_t len, enum sig_order order,
		 uint64_t raw)
{
	if (!fits(start_bit, len, order))
		return;
	if (order == SIG_INTEL) {
		for (unsigned int i = 0; i < len; i++)
			set_bit(data, start_bit + i, (unsigned int)(raw >> i) & 1u);
	} else {
		unsigned int b = start_bit;

		for (unsigned int i = 0; i < len; i++) {
			set_bit(data, b, (unsigned int)(raw >> (len - 1u - i)) & 1u);
			if (i + 1u < len)
				(void)moto_next(&b);
		}
	}
}

uint8_t crc8_j1850(const uint8_t *p, size_t n)
{
	uint8_t crc = can_e2e.crc_init;

	for (size_t i = 0; i < n; i++) {
		crc ^= p[i];
		for (unsigned int k = 0; k < 8u; k++)
			crc = (uint8_t)((crc & 0x80u) ? (uint8_t)(crc << 1) ^ can_e2e.crc_poly
						      : (uint8_t)(crc << 1));
	}
	return (uint8_t)(crc ^ can_e2e.crc_xorout);
}

uint8_t e2e_crc8(uint32_t can_id, const uint8_t *data, size_t n)
{
	uint8_t buf[2 + 8];

	if (n > 8u)
		n = 8u;
	buf[0] = (uint8_t)((can_id >> 8) & 0x07u);
	buf[1] = (uint8_t)(can_id & 0xFFu);
	memcpy(&buf[2], data, n);
	return crc8_j1850(buf, 2u + n);
}

int decode_frame(const struct can_msg_def *def, const struct gw_frame *f, double *out_values,
		 size_t out_cap)
{
	if (f->dlc != def->dlc)
		return -EBADMSG;
	if (out_cap < def->n_signals)
		return -ENOSPC;
	for (size_t i = 0; i < def->n_signals; i++) {
		const struct can_signal *s = &def->signals[i];
		int64_t raw =
			extract_bits(f->data, s->start_bit, s->length, s->order, s->is_signed);

		/* "not available" is stored as NaN (SQLite keeps it as NULL) */
		out_values[i] =
			(s->has_na && raw == s->na_raw) ? NAN : (double)raw * s->scale + s->offset;
	}
	return (int)def->n_signals;
}

enum e2e_result e2e_check(struct e2e_state *st, const struct gw_frame *f)
{
	uint8_t mask = (uint8_t)((1u << can_e2e.counter_bits) - 1u);
	uint8_t ctr = (uint8_t)(f->data[can_e2e.status_byte] & mask);
	enum e2e_result r;

	if (f->dlc <= can_e2e.crc_byte ||
	    e2e_crc8(f->can_id, f->data, can_e2e.crc_byte) != f->data[can_e2e.crc_byte])
		return E2E_BAD_CRC;
	if (!st->valid)
		r = E2E_FIRST;
	else if (ctr == st->last_counter)
		r = E2E_REPEATED;
	else if (ctr == (uint8_t)((st->last_counter + 1u) & mask))
		r = E2E_OK;
	else
		r = E2E_SKIPPED;
	st->valid = true;
	st->last_counter = ctr;
	return r;
}

void e2e_seal(struct gw_frame *f, uint8_t status_nibble, uint8_t counter)
{
	uint8_t mask = (uint8_t)((1u << can_e2e.counter_bits) - 1u);

	f->dlc = 8;
	f->data[can_e2e.status_byte] = (uint8_t)(((status_nibble & 0x0Fu) << 4) | (counter & mask));
	f->data[can_e2e.crc_byte] = e2e_crc8(f->can_id, f->data, can_e2e.crc_byte);
}
