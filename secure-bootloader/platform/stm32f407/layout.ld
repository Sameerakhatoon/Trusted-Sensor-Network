/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Node flash and RAM map: the single source of truth (spec s5.2). INCLUDEd
 * by the bootloader's check script and by every application linker script
 * (repo 3). lib/layout/tsn_layout.h repeats the values for C; the ASSERTs
 * below and test_layout keep the two in step. A broken edit fails the link
 * (M0 acceptance; scripts/check-layout.sh breaks it on purpose).
 *
 * Sector map, RM0090 s3.3: S0..S3 16 KB, S4 64 KB, S5..S11 128 KB.
 */
TSN_FLASH_BASE      = 0x08000000;
TSN_BL_BASE         = 0x08000000;  TSN_BL_SIZE       = 0x00008000;  /* S0, S1 */
TSN_BS_SECTOR_A     = 0x08008000;  TSN_BS_SECTOR_B   = 0x0800C000;  /* S2, S3 */
TSN_BS_SECTOR_SIZE  = 0x00004000;
TSN_LOG_BASE        = 0x08010000;  TSN_LOG_SIZE      = 0x00010000;  /* S4, repos 1 and 3 */
TSN_SLOT_A_BASE     = 0x08020000;  TSN_SLOT_B_BASE   = 0x08080000;  /* S5..S7, S8..S10 */
TSN_SLOT_AB_SIZE    = 0x00060000;
TSN_GOLDEN_BASE     = 0x080E0000;  TSN_GOLDEN_SIZE   = 0x00020000;  /* S11 */
TSN_HDR_REGION      = 0x00000200;  /* image header, also the VTOR pad */
TSN_SRAM_BASE       = 0x20000000;
TSN_BL_RAM_SIZE     = 0x00008000;
TSN_BOOT_SHARE_BASE = 0x2001F800;  TSN_BOOT_SHARE_SIZE = 0x00000400;
TSN_BL_RESERVED     = 0x2001FC00;
TSN_APP_RAM_END     = TSN_BOOT_SHARE_BASE; /* applications end their RAM here */

ASSERT(TSN_BL_BASE + TSN_BL_SIZE == TSN_BS_SECTOR_A, "layout: bootloader must end where S2 starts")
ASSERT(TSN_BS_SECTOR_A + TSN_BS_SECTOR_SIZE == TSN_BS_SECTOR_B, "layout: S2 and S3 must be adjacent")
ASSERT(TSN_BS_SECTOR_B + TSN_BS_SECTOR_SIZE == TSN_LOG_BASE, "layout: S3 must end where S4 starts")
ASSERT(TSN_LOG_BASE + TSN_LOG_SIZE == TSN_SLOT_A_BASE, "layout: S4 must end where slot A starts")
ASSERT(TSN_SLOT_A_BASE + TSN_SLOT_AB_SIZE == TSN_SLOT_B_BASE, "layout: slot A must end where B starts")
ASSERT(TSN_SLOT_B_BASE + TSN_SLOT_AB_SIZE == TSN_GOLDEN_BASE, "layout: slot B must end where golden starts")
ASSERT(TSN_GOLDEN_BASE + TSN_GOLDEN_SIZE == 0x08100000, "layout: golden must end at the 1 MB flash end")
ASSERT((TSN_SLOT_A_BASE % 0x20000) == 0 && (TSN_SLOT_B_BASE % 0x20000) == 0, "layout: slots on 128 KB sectors")
ASSERT(((TSN_SLOT_A_BASE + TSN_HDR_REGION) & 0x1FF) == 0, "layout: vector table needs 512-byte alignment")
ASSERT(TSN_BOOT_SHARE_BASE + TSN_BOOT_SHARE_SIZE == TSN_BL_RESERVED, "layout: boot share below the reserved block")
