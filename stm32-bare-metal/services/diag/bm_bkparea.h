/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Backup SRAM area headers (BM-RTC-08). Each area of the shared map starts
 * with a bm_bkp_area_hdr_t: magic, version, payload length and CRC-32 of the
 * payload. After the first power-up the backup SRAM holds random contents;
 * an area whose header does not check is detected and cleared.
 */
#ifndef BM_BKPAREA_H
#define BM_BKPAREA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_bkp_map.h"

/* True when area holds a header with this magic and version, a length that
 * fits in area_len, and a matching CRC-32 over the payload. */
bool bm_bkp_area_valid(const void *area, size_t area_len, uint32_t magic, uint16_t version);
/* Clear the whole area and write a fresh header for an empty payload of
 * payload_len zero bytes. */
void bm_bkp_area_reset(void *area, size_t area_len, uint32_t magic, uint16_t version, uint16_t payload_len);
/* Recompute the CRC after the owner changed the payload. */
void bm_bkp_area_seal(void *area);
/* Validate and clear when invalid; returns true if the contents were kept. */
bool bm_bkp_area_open(void *area, size_t area_len, uint32_t magic, uint16_t version, uint16_t payload_len);

#endif /* BM_BKPAREA_H */
