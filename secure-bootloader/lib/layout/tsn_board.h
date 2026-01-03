/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The board identity the bootloader checks images against (HW_ID TLV,
 * docs/image-format.md section 5 step 2) and reports in DID 0xF191.
 * Published in lib/ so the application (repo 3) and the gateway (repo 4)
 * use the same values instead of copies.
 */
#ifndef TSN_BOARD_H
#define TSN_BOARD_H

#define TSN_BOARD_ID          0x4071u /* STM32F407 Discovery (MB997) sensor node */
#define TSN_BOARD_REV         1u      /* MB997; the revision is not readable by software */
#define TSN_BOARD_FLASH_KB    1024u   /* must equal the flash size register at 0x1FFF7A22 */

#endif /* TSN_BOARD_H */
