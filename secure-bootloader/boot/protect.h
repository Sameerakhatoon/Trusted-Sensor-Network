/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Device protection (spec s6.2): option-byte decoding from FLASH_OPTCR
 * (RM0090 s3.9.9: OPTLOCK bit 0, OPTSTRT 1, BOR_LEV 3:2, WDG_SW 5,
 * nRST_STOP 6, nRST_STDBY 7, RDP 15:8, nWRP 27:16; reset value 0x0FFFAAED),
 * the profile check (SB-PROT-05) and the runtime lock (SB-PROT-04).
 */
#ifndef TSN_PROTECT_H
#define TSN_PROTECT_H

#include <stdbool.h>
#include <stdint.h>

#define RDP_LEVEL0_BYTE    0xAAu
#define RDP_LEVEL2_BYTE    0xCCu
#define RDP_PROVISION_BYTE 0x55u /* level 1, recognisable in logs */

#define BOR_LEVEL3 0u /* BOR_LEV = 00: level 3, about 2.7 V (DS8626 check item) */
#define BOR_OFF    3u

#define WRP_PROD_MASK ((1u << 0) | (1u << 1) | (1u << 11)) /* S0, S1, S11 protected */

typedef struct {
    bool optlock;
    uint8_t bor_lev; /* raw 2-bit field */
    bool wdg_sw;     /* 1: software watchdog, 0: hardware */
    uint8_t rdp_byte;
    uint8_t rdp_level; /* 0, 1 or 2 */
    uint16_t nwrp;     /* bit i = 1: sector i NOT write-protected */
} optbytes_t;

void optbytes_decode(uint32_t optcr, optbytes_t *out);
/* Production: RDP >= 1, S0/S1/S11 protected, BOR level 3, hardware IWDG.
 * Dev: RDP 0 (WRP free for testing). */
bool optbytes_match(const optbytes_t *o, bool production);
/* DID 0xFD00 byte 27 bits 1 to 4 (production, RDP >= 1, WRP as expected,
 * mismatch). */
uint8_t optbytes_flags(const optbytes_t *o, bool production);
/* Canonical 4-byte encoding hashed into measured-boot event 2. */
void optbytes_canonical(const optbytes_t *o, uint8_t out[4]);
/* The value FLASH_OPTCR is programmed to at provisioning (s6.2.5). */
uint32_t optbytes_provision_value(uint32_t current);

/* Target only: lock FLASH_OPTCR until the next reset by a wrong key
 * sequence, with the bus fault masked (s6.2.3). 0 if OPTLOCK reads 1. */
int protect_lock_until_reset(void);

#endif /* TSN_PROTECT_H */
