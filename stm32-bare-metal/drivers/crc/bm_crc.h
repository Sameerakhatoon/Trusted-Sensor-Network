/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Hardware CRC unit (section 6.19, RM0090 CRC calculation unit).
 *
 * Fixed polynomial 0x04C11DB7, 32-bit words, no reflection, no final XOR:
 * CRC-32/MPEG-2 on the bytes of each word taken most significant first. A
 * byte stream packed little-endian into words on this core must be byte
 * swapped per word to match the textbook CRC-32/MPEG-2 of the stream. The
 * unit has no initial-value register on the F4, so a stream whose length is
 * not a multiple of four is finished in software from the unit's result:
 * "123456789" (two words in hardware, one byte in software) gives the
 * catalogue check value 0x0376E6E7 (UT-CRC-02, HIL-CRC-01).
 * The protocol uses software CRC-32 instead (ADR-006).
 *
 * Not reentrant: a lock flag returns BM_ERR_BUSY to a second caller, for
 * example an interrupt using it while main is mid-calculation (BM-CRC-03).
 */
#ifndef BM_CRC_H
#define BM_CRC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

/* Reset the unit, feed n words, return CRC_DR. */
bm_err_t bm_crc_hw(const uint32_t *words, size_t n_words, uint32_t *out) BM_MUST_CHECK;
/* As bm_crc_hw for data that arrives in chunks: reset only when first is
 * true, otherwise continue from the value the unit holds. The caller makes
 * sure nothing else used the unit between chunks (HIL-DMA-01). */
bm_err_t bm_crc_hw_continue(const uint32_t *words, size_t n_words, bool first, uint32_t *out) BM_MUST_CHECK;
/* CRC-32/MPEG-2 of a byte stream: whole big-endian words in hardware, the
 * remaining 0 to 3 bytes in software. */
bm_err_t bm_crc_hw_bytes_be(const uint8_t *data, size_t len, uint32_t *out) BM_MUST_CHECK;

#endif /* BM_CRC_H */
