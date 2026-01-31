/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Extra link-time checks for the bootloader image, passed after repo 1's
 * linker template (bm_add_firmware). The image itself is laid out by that
 * template with FLASH_ORIGIN 0x08000000 and FLASH_LENGTH 32 KB.
 */
INCLUDE layout.ld

ASSERT(__vectors_start == TSN_BL_BASE, "bootloader: vector table must be at 0x08000000")
ASSERT(__image_end <= TSN_BL_BASE + TSN_BL_SIZE, "bootloader: image overflows S0 and S1")
/* SB-SIZE-01 is enforced on .text + .data by tools/ci/size_report.py (CI-04);
 * here the hard ceiling: never into S2. SB-SIZE-02: RAM in SRAM1 below 32 KB. */
ASSERT(__bss_end <= TSN_SRAM_BASE + TSN_BL_RAM_SIZE, "bootloader: SRAM1 use exceeds 32 KB (SB-SIZE-02)")
ASSERT(__data_load + (__data_end - __data_start) <= TSN_BL_BASE + TSN_BL_SIZE, "bootloader: .data image overflows")
