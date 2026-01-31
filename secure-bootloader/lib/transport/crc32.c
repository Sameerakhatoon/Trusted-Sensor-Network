/* SPDX-License-Identifier: Apache-2.0 */
#include "crc32.h"

/*
 * Two implementations, chosen at build time by measurement (CI-04 reports
 * the size of each): the bitwise loop costs about 60 bytes of code and
 * 8 iterations per byte; the 1 KB table costs 1 KB of flash and one
 * lookup per byte. The bootloader only CRCs 60-byte records, UART frames
 * and the running transfer, so the bitwise form is the default.
 */
#if defined(TSN_CRC32_TABLE) && (TSN_CRC32_TABLE == 1)
static uint32_t crc_table[256];
static int crc_table_ready;

static void crc32_make_table(void)
{
    for (uint32_t n = 0u; n < 256u; n++) {
        uint32_t c = n;
        for (uint32_t k = 0u; k < 8u; k++) {
            c = ((c & 1u) != 0u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        crc_table[n] = c;
    }
    crc_table_ready = 1;
}

uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    if (crc_table_ready == 0) {
        crc32_make_table();
    }
    for (size_t i = 0u; i < len; i++) {
        crc = crc_table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}
#else
uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    for (size_t i = 0u; i < len; i++) {
        crc ^= data[i];
        for (uint32_t k = 0u; k < 8u; k++) {
            uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return crc;
}
#endif

uint32_t crc32(const uint8_t *data, size_t len)
{
    return ~crc32_update(CRC32_INIT, data, len);
}
