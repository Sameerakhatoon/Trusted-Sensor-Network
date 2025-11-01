/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Consistent Overhead Byte Stuffing (Cheshire and Baker, IEEE/ACM ToN 1999).
 *
 * The encoded output contains no 0x00 byte, so 0x00 delimits frames on the
 * wire and a receiver resynchronises at the next 0x00 after any error. The
 * overhead is at most one byte per 254 input bytes, plus one.
 */
#ifndef BM_COBS_H
#define BM_COBS_H

#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_COBS_MAX_ENCODED(n) ((n) + ((n) / 254U) + 1U)

/* Returns the encoded length (no delimiter), or 0 if cap is too small. */
size_t bm_cobs_encode(const uint8_t *in, size_t len, uint8_t *out, size_t cap);
/* Decodes one frame (without its delimiter). BM_ERR_BADARG for a zero byte
 * inside the frame or a code that runs past the end; BM_ERR_NOSPACE when the
 * output does not fit. */
bm_err_t bm_cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t cap, size_t *out_len);

#endif /* BM_COBS_H */
