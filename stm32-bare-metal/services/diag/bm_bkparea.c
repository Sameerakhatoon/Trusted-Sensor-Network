/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_bkparea.h"

#include <string.h>

#include "bm_crc32.h"

bool bm_bkp_area_valid(const void *area, size_t area_len, uint32_t magic, uint16_t version)
{
    bm_bkp_area_hdr_t h;
    if ((area == NULL) || (area_len < sizeof h)) {
        return false;
    }
    (void)memcpy(&h, area, sizeof h);
    if ((h.magic != magic) || (h.version != version) || ((size_t)h.length > (area_len - sizeof h))) {
        return false;
    }
    return bm_crc32(0U, (const uint8_t *)area + sizeof h, h.length) == h.crc32;
}

void bm_bkp_area_seal(void *area)
{
    bm_bkp_area_hdr_t h;
    (void)memcpy(&h, area, sizeof h);
    h.crc32 = bm_crc32(0U, (const uint8_t *)area + sizeof h, h.length);
    (void)memcpy(area, &h, sizeof h);
}

void bm_bkp_area_reset(void *area, size_t area_len, uint32_t magic, uint16_t version, uint16_t payload_len)
{
    bm_bkp_area_hdr_t h;
    if ((area == NULL) || (area_len < sizeof h)) {
        return;
    }
    (void)memset(area, 0, area_len);
    h.magic = magic;
    h.version = version;
    h.length = ((size_t)payload_len > (area_len - sizeof h)) ? (uint16_t)(area_len - sizeof h) : payload_len;
    h.crc32 = 0U;
    (void)memcpy(area, &h, sizeof h);
    bm_bkp_area_seal(area);
}

bool bm_bkp_area_open(void *area, size_t area_len, uint32_t magic, uint16_t version, uint16_t payload_len)
{
    if (bm_bkp_area_valid(area, area_len, magic, version)) {
        return true;
    }
    bm_bkp_area_reset(area, area_len, magic, version, payload_len);
    return false;
}
