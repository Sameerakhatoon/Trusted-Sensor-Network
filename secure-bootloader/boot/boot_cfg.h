/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The reviewed list of differences between the dev and prod profiles
 * (spec s6.2.4 item 6). Everything else is the same source, so tests on
 * dev builds stay meaningful for prod.
 */
#ifndef TSN_BOOT_CFG_H
#define TSN_BOOT_CFG_H

#include <stdint.h>

#include "tsn_board.h" /* TSN_BOARD_ID, TSN_BOARD_REV (published in lib/) */

#define TSN_BL_VERSION_MAJOR 0u
#define TSN_BL_VERSION_MINOR 2u
#define TSN_BL_VERSION_PATCH 4u
#define TSN_BL_VERSION                                                                             \
    ((TSN_BL_VERSION_MAJOR << 24) | (TSN_BL_VERSION_MINOR << 16) | TSN_BL_VERSION_PATCH)

#if defined(TSN_PROFILE_PROD) && (TSN_PROFILE_PROD == 1)
#define TSN_PRODUCTION    1  /* DEV certificates refused (SB-KEY-03) */
#define TSN_BOOT_CATCH_MS 0u /* SB-BOOT-09: no catch window */
#define TSN_USE_OTP       1  /* OTP floors (SB-CTR-05) */
#else
#define TSN_PRODUCTION 0
/* The M10 measurement build (comparison/mcuboot/measure.sh) sets 0 so that
 * the boot-time comparison does not count the catch window's busy wait. */
#ifndef TSN_BOOT_CATCH_MS
#define TSN_BOOT_CATCH_MS 200u
#endif
#define TSN_USE_OTP       0 /* SB-CTR-07: never write OTP */
#endif

#define TSN_PROG_MAGIC       0x50524F47u /* "PROG" in RTC_BKP0R (SB-BOOT-08) */
#define TSN_BKP_PROG         0u
#define TSN_BKP_FAIL         1u
#define TSN_BUTTON_MS        100u
#define TSN_RECOVERY_IDLE_MS 120000u /* only when entered by request with an image present */

#endif /* TSN_BOOT_CFG_H */
