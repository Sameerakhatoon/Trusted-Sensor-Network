/* SPDX-License-Identifier: Apache-2.0 */
/*
 * CRC-32/ISO-HDLC, the zlib CRC: reflected polynomial 0xEDB88320, init and
 * final XOR 0xFFFFFFFF. Used by metadata records, the UART link and
 * RequestTransferExit. Not the F4 CRC unit, which computes a different,
 * unreflected variant (spec s6.5.2).
 */
#ifndef TSN_CRC32_H
#define TSN_CRC32_H

#include <stddef.h>
#include <stdint.h>

#define CRC32_INIT 0xFFFFFFFFu

/* Raw register update: start from CRC32_INIT, finish with ~crc. */
uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len);
/* One-shot zlib-compatible CRC: crc32(b"...") == zlib.crc32(b"..."). */
uint32_t crc32(const uint8_t *data, size_t len);

#endif /* TSN_CRC32_H */
