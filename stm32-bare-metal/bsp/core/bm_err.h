/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Common return type for every public driver and service function
 * (section 6 conventions). BM_OK is 0; errors are negative. The flash driver
 * adds its own codes from -100 (section 6.18).
 */
#ifndef BM_ERR_H
#define BM_ERR_H

typedef enum {
    BM_OK = 0,
    BM_ERR_TIMEOUT = -1,
    BM_ERR_BUSY = -2,
    BM_ERR_NACK = -3,
    BM_ERR_BUS = -4,
    BM_ERR_ARLO = -5,
    BM_ERR_OVR = -6,
    BM_ERR_BADARG = -7,
    BM_ERR_BADADDR = -8,
    BM_ERR_HW = -9,
    BM_ERR_NOSPACE = -10,
    BM_ERR_CRC = -11,
    BM_ERR_STATE = -12,
    BM_ERR_RANGE = -13,
    BM_ERR_SCL_STUCK = -14,
    BM_ERR_UNSUPPORTED = -15,
    /* Flash controller errors, one per FLASH_SR flag (BM-FLASH-05). */
    BM_FLASH_ERR_PGS = -100,
    BM_FLASH_ERR_PGP = -101,
    BM_FLASH_ERR_PGA = -102,
    BM_FLASH_ERR_WRP = -103,
    BM_FLASH_ERR_OP = -104,
} bm_err_t;

/* Mark functions whose result must be checked (coding standard, 9.1). */
#if defined(__GNUC__)
#define BM_MUST_CHECK __attribute__((warn_unused_result))
#else
#define BM_MUST_CHECK
#endif

const char *bm_err_name(bm_err_t err);

/* Explicitly discard a result that is checked elsewhere or does not matter.
 * GCC's warn_unused_result cannot be silenced with a (void) cast. */
static inline void bm_ignore(bm_err_t err)
{
    (void)err;
}

#endif /* BM_ERR_H */
