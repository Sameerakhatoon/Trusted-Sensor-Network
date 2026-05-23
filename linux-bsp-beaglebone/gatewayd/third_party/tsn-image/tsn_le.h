/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Little-endian field access for the on-flash formats (image header, TLVs,
 * key certificates, boot state records). Every target of this code is
 * little-endian (Cortex-M4 and x86-64 hosts), so a memcpy of the field is
 * the value: GCC turns it into one unaligned LDR/STR on the M4 (ARMv7-M
 * allows unaligned word access to normal memory), which is much smaller
 * than byte shifts inlined at every call site (ADR-13 size work). The
 * static assertion stops a build for a big-endian target.
 */
#ifndef TSN_LE_H
#define TSN_LE_H

#include <stdint.h>
#include <string.h>

_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "on-flash formats assume little-endian");

static inline uint32_t le32(const uint8_t *p)
{
    uint32_t v;
    (void)memcpy(&v, p, sizeof(v));
    return v;
}

static inline uint16_t le16(const uint8_t *p)
{
    uint16_t v;
    (void)memcpy(&v, p, sizeof(v));
    return v;
}

static inline void put_le32(uint8_t *p, uint32_t v)
{
    (void)memcpy(p, &v, sizeof(v));
}

static inline void put_le16(uint8_t *p, uint16_t v)
{
    (void)memcpy(p, &v, sizeof(v));
}

#endif /* TSN_LE_H */
