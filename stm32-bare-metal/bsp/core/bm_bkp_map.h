/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Backup domain map shared by repos 1, 2 and 3 (shared contract in 00-index.md,
 * BM-RTC-08). Do not change an offset without a coordinated contract change.
 *
 * Backup SRAM, 4 KB at 0x40024000 (RM0090 memory map):
 *   0x000 to 0x0FF  boot mailbox            owner: repo 2
 *   0x100 to 0x4FF  crash record            owner: repo 1 (bm_crash_record_v1)
 *                   0x400 to 0x4FF, after the 416-byte record, is the repo 1
 *                   bench test area (HIL-RTC-03 retention pattern)
 *   0x500 to 0xCFF  event and log ring      owner: repo 1 (repo 3 appends)
 *   0xD00 to 0xFFF  application             owner: repo 3
 *
 * RTC backup registers (RM0090 RTC chapter, RTC_BKPxR):
 *   BKP0R to BKP3R  bootloader (BKP0R = "PROG" 0x50524F47 requests recovery,
 *                   BKP1R consecutive-failure counter)          owner: repo 2
 *   BKP4R           software reset reason (BM-RST-02)           owner: repo 1
 *   BKP5R           boot counter                                owner: repo 1
 *   BKP6R           watchdog reset counters (IWDG low half, WWDG high half)
 *   BKP7R           crash counter (low half), assert-storm state (high half)
 *   BKP8R           supervision breadcrumb (BM-WDG-07)          owner: repo 1
 *   BKP9R           bench flags of test images (boot trace)     owner: repo 1
 *
 * Each backup SRAM area starts with a bm_bkp_area_hdr_t (magic, version,
 * length, CRC-32) so random contents after the first power-up are detected and
 * the area is cleared (BM-RTC-08).
 */
#ifndef BM_BKP_MAP_H
#define BM_BKP_MAP_H

#include <stdint.h>

#define BM_BKPSRAM_MAILBOX_OFF 0x000U
#define BM_BKPSRAM_MAILBOX_LEN 0x100U
#define BM_BKPSRAM_CRASH_OFF   0x100U
#define BM_BKPSRAM_CRASH_LEN   0x400U
#define BM_BKPSRAM_LOG_OFF     0x500U
#define BM_BKPSRAM_LOG_LEN     0x800U
#define BM_BKPSRAM_APP_OFF     0xD00U
#define BM_BKPSRAM_APP_LEN     0x300U
#define BM_BKPSRAM_TEST_OFF    0x400U
#define BM_BKPSRAM_TEST_LEN    0x100U

#define BM_BKP_REG_BOOT_REQUEST 0U
#define BM_BKP_REG_BOOT_FAILS   1U
#define BM_BKP_REG_RESET_REASON 4U
#define BM_BKP_REG_BOOT_COUNT   5U
#define BM_BKP_REG_WDG_COUNTS   6U
#define BM_BKP_REG_CRASH_COUNT  7U
#define BM_BKP_REG_SUP_CRUMB    8U
#define BM_BKP_REG_BENCH        9U

typedef enum {
    BM_BKP_AREA_MAILBOX = 0,
    BM_BKP_AREA_CRASH = 1,
    BM_BKP_AREA_LOG = 2,
    BM_BKP_AREA_APP = 3,
} bm_bkp_area_t;

/* Header at the start of the log and application areas. */
typedef struct {
    uint32_t magic;   /* area-specific magic */
    uint16_t version; /* layout version */
    uint16_t length;  /* bytes covered by crc32, after this header */
    uint32_t crc32;   /* CRC-32/ISO-HDLC over the payload */
} bm_bkp_area_hdr_t;

/* Software reset reasons written to BKP4R before a reset (BM-RST-02). The
 * upper half holds a marker so a value left by older firmware is not
 * mistaken for a reason. */
#define BM_RESET_REASON_MARK 0xB5000000UL
typedef enum {
    BM_SWRESET_NONE = 0,
    BM_SWRESET_CRASH = 1,
    BM_SWRESET_ASSERT = 2,
    BM_SWRESET_HOST = 3,
    BM_SWRESET_MAIN_RETURNED = 4,
    BM_SWRESET_WDG_EARLY = 5,
    BM_SWRESET_CLOCK = 6,
} bm_swreset_reason_t;

#endif /* BM_BKP_MAP_H */
