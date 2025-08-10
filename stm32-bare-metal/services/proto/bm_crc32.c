/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_crc32.h"

/* Half-byte tables: 16 entries each, 64 bytes of flash instead of 1 KB. */
static const uint32_t s_hdlc_nibble[16] = {
    0x00000000UL, 0x1DB71064UL, 0x3B6E20C8UL, 0x26D930ACUL, 0x76DC4190UL, 0x6B6B51F4UL,
    0x4DB26158UL, 0x5005713CUL, 0xEDB88320UL, 0xF00F9344UL, 0xD6D6A3E8UL, 0xCB61B38CUL,
    0x9B64C2B0UL, 0x86D3D2D4UL, 0xA00AE278UL, 0xBDBDF21CUL,
};

uint32_t bm_crc32(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    crc = ~crc;
    for (size_t i = 0U; i < len; i++) {
        crc ^= p[i];
        crc = (crc >> 4) ^ s_hdlc_nibble[crc & 0x0FU];
        crc = (crc >> 4) ^ s_hdlc_nibble[crc & 0x0FU];
    }
    return ~crc;
}

uint32_t bm_crc32_mpeg2(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0U; i < len; i++) {
        crc ^= (uint32_t)p[i] << 24;
        for (uint32_t b = 0U; b < 8U; b++) {
            crc = ((crc & 0x80000000UL) != 0U) ? ((crc << 1) ^ 0x04C11DB7UL) : (crc << 1);
        }
    }
    return crc;
}

uint8_t bm_crc8(uint8_t crc, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0U; i < len; i++) {
        crc ^= p[i];
        for (uint32_t b = 0U; b < 8U; b++) {
            crc = ((crc & 0x80U) != 0U) ? (uint8_t)((crc << 1) ^ 0x07U) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}
