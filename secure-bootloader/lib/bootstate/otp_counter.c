/* SPDX-License-Identifier: Apache-2.0 */
#include "otp_counter.h"

#include "tsn_layout.h"

typedef struct {
    uint8_t first_block;
    uint8_t n_blocks;
} otp_region_t;

/* Block allocation, spec s6.6.2 table. Blocks 7 to 14 reserved, block 15
 * is the HIL test block on the development board. */
static const otp_region_t k_region[4] = {
    {0u, 4u}, /* OTP_CTR_APP: 128 increments */
    {4u, 1u}, /* OTP_CTR_GOLDEN */
    {5u, 1u}, /* OTP_CTR_KEYSERIAL */
    {6u, 1u}, /* OTP_CTR_ROOTREV: byte i = 0x00 means root i revoked */
};

#define ROOTREV_ROOTS 3u

uint32_t otp_ctr_capacity(otp_ctr_id_t id)
{
    uint32_t cap = 0u;
    if (id == OTP_CTR_ROOTREV) {
        cap = ROOTREV_ROOTS;
    } else if ((uint32_t)id < 3u) {
        cap = (uint32_t)k_region[id].n_blocks * TSN_OTP_BLOCK_SIZE;
    } else {
        cap = 0u;
    }
    return cap;
}

#if defined(TSN_OTP_COUNTERS) && (TSN_OTP_COUNTERS == 1)

static const otp_if_t *g_otp;

void otp_ctr_init(const otp_if_t *otp)
{
    g_otp = otp;
}

static bool region_locked(otp_ctr_id_t id)
{
    for (uint8_t b = 0u; b < k_region[id].n_blocks; b++) {
        uint8_t lock = 0xFFu;
        uint32_t addr = TSN_OTP_LOCK_BASE + k_region[id].first_block + b;
        if ((g_otp->read(g_otp->ctx, addr, &lock, 1u) != 0) || (lock != 0xFFu)) {
            return true;
        }
    }
    return false;
}

static uint32_t region_addr(otp_ctr_id_t id, uint32_t i)
{
    return TSN_OTP_BASE + ((uint32_t)k_region[id].first_block * TSN_OTP_BLOCK_SIZE) + i;
}

uint32_t otp_ctr_read(otp_ctr_id_t id, bool *tamper)
{
    uint32_t value = 0u;
    bool gap = false;
    bool seen_blank = false;

    if ((g_otp == NULL) || ((uint32_t)id > (uint32_t)OTP_CTR_ROOTREV)) {
        return 0u;
    }
    if (id == OTP_CTR_ROOTREV) {
        for (uint32_t i = 0u; i < ROOTREV_ROOTS; i++) {
            uint8_t b = 0xFFu;
            (void)g_otp->read(g_otp->ctx, region_addr(id, i), &b, 1u);
            if (b != 0xFFu) {
                value |= (1u << i); /* a torn byte counts as revoked */
            }
        }
    } else {
        uint32_t cap = otp_ctr_capacity(id);
        for (uint32_t i = 0u; i < cap; i++) {
            uint8_t b = 0xFFu;
            (void)g_otp->read(g_otp->ctx, region_addr(id, i), &b, 1u);
            if (b != 0xFFu) {
                /* Value = one past the last programmed byte: a torn 0x7F
                 * counts, and a gap errs upward, the safe direction for
                 * a floor (spec s6.6.2). */
                value = i + 1u;
                if (seen_blank) {
                    gap = true;
                }
            } else {
                seen_blank = true;
            }
        }
    }
    if (tamper != NULL) {
        *tamper = gap || region_locked(id);
    }
    return value;
}

int otp_ctr_raise_to(otp_ctr_id_t id, uint32_t value)
{
    int rc = OTP_CTR_OK;
    uint32_t cap = otp_ctr_capacity(id);

    if ((g_otp == NULL) || ((uint32_t)id > (uint32_t)OTP_CTR_ROOTREV)) {
        return OTP_CTR_ERR;
    }
    if (id == OTP_CTR_ROOTREV) {
        for (uint32_t i = 0u; i < ROOTREV_ROOTS; i++) {
            if ((value & (1u << i)) != 0u) {
                uint8_t b = 0xFFu;
                (void)g_otp->read(g_otp->ctx, region_addr(id, i), &b, 1u);
                if ((b != 0x00u) &&
                    (g_otp->program_byte(g_otp->ctx, region_addr(id, i), 0x00u) != 0)) {
                    return OTP_CTR_ERR;
                }
            }
        }
        return OTP_CTR_OK;
    }
    if (value > cap) {
        value = cap;
        rc = OTP_CTR_SATURATED;
    }
    /* Byte writes (x8 parallelism), lowest first, so a cut leaves a clean
     * prefix plus at most one partially programmed byte. */
    for (uint32_t i = 0u; i < value; i++) {
        uint8_t b = 0xFFu;
        (void)g_otp->read(g_otp->ctx, region_addr(id, i), &b, 1u);
        if (b != 0x00u) {
            if (g_otp->program_byte(g_otp->ctx, region_addr(id, i), 0x00u) != 0) {
                return OTP_CTR_ERR;
            }
        }
    }
    return rc;
}

#else /* dev profile: no OTP access at all */

void otp_ctr_init(const otp_if_t *otp)
{
    (void)otp;
}

uint32_t otp_ctr_read(otp_ctr_id_t id, bool *tamper)
{
    (void)id;
    if (tamper != NULL) {
        *tamper = false;
    }
    return 0u;
}

int otp_ctr_raise_to(otp_ctr_id_t id, uint32_t value)
{
    (void)id;
    (void)value;
    return OTP_CTR_OK;
}

#endif
