/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Software CRC-32 (ADR-006).
 *
 * bm_crc32: CRC-32/ISO-HDLC, the zlib CRC: polynomial 0x04C11DB7 reflected
 * (0xEDB88320), initial value and final XOR 0xFFFFFFFF. Check value for
 * "123456789" is 0xCBF43926 (Cook's CRC catalogue). Pass 0 as the starting
 * crc and chain calls by passing the previous result, as with zlib.crc32().
 *
 * bm_crc32_mpeg2: CRC-32/MPEG-2, polynomial 0x04C11DB7 not reflected,
 * initial value 0xFFFFFFFF, no final XOR, check value 0x0376E6E7. This is
 * what the STM32F4 hardware CRC unit computes when fed big-endian words; it
 * exists so the host can verify device results (BM-CRC-02).
 */
#ifndef BM_CRC32_H
#define BM_CRC32_H

#include <stddef.h>
#include <stdint.h>

uint32_t bm_crc32(uint32_t crc, const void *data, size_t len);
uint32_t bm_crc32_mpeg2(uint32_t crc, const void *data, size_t len);
#define BM_CRC32_MPEG2_INIT 0xFFFFFFFFUL

/* CRC-8 polynomial 0x07 (CRC-8/SMBUS), used for log ring records. */
uint8_t bm_crc8(uint8_t crc, const void *data, size_t len);

#endif /* BM_CRC32_H */
