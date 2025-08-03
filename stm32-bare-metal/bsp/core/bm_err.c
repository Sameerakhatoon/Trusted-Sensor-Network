/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_err.h"

const char *bm_err_name(bm_err_t err)
{
    switch (err) {
    case BM_OK:
        return "OK";
    case BM_ERR_TIMEOUT:
        return "TIMEOUT";
    case BM_ERR_BUSY:
        return "BUSY";
    case BM_ERR_NACK:
        return "NACK";
    case BM_ERR_BUS:
        return "BUS";
    case BM_ERR_ARLO:
        return "ARLO";
    case BM_ERR_OVR:
        return "OVR";
    case BM_ERR_BADARG:
        return "BADARG";
    case BM_ERR_BADADDR:
        return "BADADDR";
    case BM_ERR_HW:
        return "HW";
    case BM_ERR_NOSPACE:
        return "NOSPACE";
    case BM_ERR_CRC:
        return "CRC";
    case BM_ERR_STATE:
        return "STATE";
    case BM_ERR_RANGE:
        return "RANGE";
    case BM_ERR_SCL_STUCK:
        return "SCL_STUCK";
    case BM_ERR_UNSUPPORTED:
        return "UNSUPPORTED";
    case BM_FLASH_ERR_PGS:
        return "FLASH_PGS";
    case BM_FLASH_ERR_PGP:
        return "FLASH_PGP";
    case BM_FLASH_ERR_PGA:
        return "FLASH_PGA";
    case BM_FLASH_ERR_WRP:
        return "FLASH_WRP";
    case BM_FLASH_ERR_OP:
        return "FLASH_OP";
    default:
        return "UNKNOWN";
    }
}
