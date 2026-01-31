/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Checks for an application image linked into a slot (the test images here,
 * and the template for repo 3, see golden_app.ld.in). Passed after repo 1's
 * linker template configured with FLASH_ORIGIN = slot base and
 * IMAGE_HEADER_SIZE = 0x200.
 */
INCLUDE layout.ld

ASSERT(__vectors_start == __flash_origin + TSN_HDR_REGION, "app: vector table must sit at slot base + 0x200")
ASSERT(__image_end <= __flash_origin + __flash_length - 0x400, "app: image leaves no room for the 1 KB TLV reserve")
ASSERT(__sram2_bss_end <= TSN_APP_RAM_END, "app: RAM overlaps the boot share at 0x2001F800")
