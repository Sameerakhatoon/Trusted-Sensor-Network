/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SB-IMG-08: the HW_ID TLV must name this board, its revision must lie in
 * the image's range, and its flash size must equal the flash size register
 * (0x1FFF7A22, RM0090 s39.2). DBGMCU_IDCODE is deliberately not used: it can
 * read as zero without a debugger on this family (ES0182).
 */
#include "image.h"

uint8_t hwid_check(const image_parsed_t *p, const verify_policy_t *pol)
{
    if ((p->hw_board != pol->board_id) || (pol->board_rev < p->hw_rev_min) ||
        (pol->board_rev > p->hw_rev_max) || (p->hw_flash_kb != pol->flash_kb)) {
        return RSN_HW_ID;
    }
    return RSN_OK;
}
