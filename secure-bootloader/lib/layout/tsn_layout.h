/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Node flash and RAM layout, as C constants.
 *
 * This header and platform/stm32f407/layout.ld describe the same map and
 * must agree; test_layout.c checks the values against each other through
 * the generated layout_check.h. Sector map from RM0090 s3.3 table 5
 * (1 MB part: four 16 KB, one 64 KB, seven 128 KB sectors).
 */
#ifndef TSN_LAYOUT_H
#define TSN_LAYOUT_H

#include <stdint.h>

#define TSN_FLASH_BASE        0x08000000u
#define TSN_FLASH_SIZE        0x00100000u

#define TSN_BL_BASE           0x08000000u /* S0, S1 */
#define TSN_BL_SIZE           0x00008000u

#define TSN_BS_SECTOR_A       0x08008000u /* S2 */
#define TSN_BS_SECTOR_B       0x0800C000u /* S3 */
#define TSN_BS_SECTOR_SIZE    0x00004000u

#define TSN_LOG_BASE          0x08010000u /* S4, repo 1 and repo 3 */
#define TSN_LOG_SIZE          0x00010000u

#define TSN_SLOT_A_BASE       0x08020000u /* S5 to S7 */
#define TSN_SLOT_B_BASE       0x08080000u /* S8 to S10 */
#define TSN_SLOT_AB_SIZE      0x00060000u
#define TSN_GOLDEN_BASE       0x080E0000u /* S11 */
#define TSN_GOLDEN_SIZE       0x00020000u

#define TSN_HDR_REGION        0x00000200u /* header region, also the VTOR pad */
#define TSN_TLV_RESERVE       0x00000400u /* SB-IMG-09 */

#define TSN_OTP_BASE          0x1FFF7800u /* RM0090 s3.8 */
#define TSN_OTP_BLOCKS        16u
#define TSN_OTP_BLOCK_SIZE    32u
#define TSN_OTP_LOCK_BASE     0x1FFF7A00u
#define TSN_UID_BASE          0x1FFF7A10u /* RM0090 s39.1 */
#define TSN_FLASH_SIZE_REG    0x1FFF7A22u /* RM0090 s39.2, in KB */

#define TSN_SRAM_BASE         0x20000000u
#define TSN_CCM_BASE          0x10000000u /* 64 KB, stacks (00-index.md node memory) */
#define TSN_CCM_SIZE          0x00010000u
#define TSN_BL_RAM_SIZE       0x00008000u
#define TSN_BOOT_SHARE_BASE   0x2001F800u
#define TSN_BOOT_SHARE_SIZE   0x00000400u
#define TSN_BL_RESERVED_BASE  0x2001FC00u

#define TSN_SLOT_A            0u
#define TSN_SLOT_B            1u
#define TSN_SLOT_GOLDEN       2u
#define TSN_SLOT_NONE         0xFFu

#define TSN_BOARD_ID          0x4071u /* F407 Discovery node */
#define TSN_MCU_DEV_ID        0x0413u /* DBGMCU_IDCODE DEV_ID of the F405/407 */

/* SB-HO-01 as reconciled with the shared memory contract: the initial MSP
 * is 8-byte aligned and lies at or below the top of SRAM below the boot
 * share, or of the CCM, where repo 1's linker template and repo 3 put the
 * main stack. Never inside or above the boot share. */
static inline int tsn_msp_valid(uint32_t msp)
{
    int in_sram = (msp > TSN_SRAM_BASE) && (msp <= TSN_BOOT_SHARE_BASE);
    int in_ccm = (msp > TSN_CCM_BASE) && (msp <= (TSN_CCM_BASE + TSN_CCM_SIZE));
    return ((in_sram != 0) || (in_ccm != 0)) && ((msp & 7u) == 0u);
}

static inline uint32_t tsn_slot_base(uint8_t slot)
{
    uint32_t base = 0u;
    if (slot == TSN_SLOT_A) {
        base = TSN_SLOT_A_BASE;
    } else if (slot == TSN_SLOT_B) {
        base = TSN_SLOT_B_BASE;
    } else if (slot == TSN_SLOT_GOLDEN) {
        base = TSN_GOLDEN_BASE;
    } else {
        base = 0u;
    }
    return base;
}

static inline uint32_t tsn_slot_size(uint8_t slot)
{
    uint32_t size = 0u;
    if ((slot == TSN_SLOT_A) || (slot == TSN_SLOT_B)) {
        size = TSN_SLOT_AB_SIZE;
    } else if (slot == TSN_SLOT_GOLDEN) {
        size = TSN_GOLDEN_SIZE;
    } else {
        size = 0u;
    }
    return size;
}

#endif /* TSN_LAYOUT_H */
