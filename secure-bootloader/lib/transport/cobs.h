/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Consistent Overhead Byte Stuffing (Cheshire and Baker, IEEE/ACM ToN
 * 1999). The encoder removes every 0x00 so that 0x00 can delimit frames;
 * the overhead is at most one byte per 254 bytes, plus one.
 */
#ifndef TSN_COBS_H
#define TSN_COBS_H

#include <stddef.h>
#include <stdint.h>

#define COBS_OK          0
#define COBS_ERR_ZERO   (-1) /* a 0x00 inside the encoded data */
#define COBS_ERR_CODE   (-2) /* a code byte points past the end */
#define COBS_ERR_SPACE  (-3) /* output buffer too small */

/* Worst-case encoded size for len input bytes (no delimiter). */
#define COBS_MAX_ENCODED(len) ((len) + ((len) / 254u) + 1u)

/* Returns the encoded length, or 0 if out_cap is too small. */
size_t cobs_encode(const uint8_t *in, size_t len, uint8_t *out, size_t out_cap);
/* Decodes one frame without its 0x00 delimiter. */
int cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t out_cap, size_t *out_len);

#endif /* TSN_COBS_H */
