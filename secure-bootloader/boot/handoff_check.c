/* SPDX-License-Identifier: Apache-2.0 */
#include "handoff.h"

#include "tsn_layout.h"

int handoff_check(const handoff_target_t *t, uint32_t payload_lo, uint32_t payload_hi)
{
    uint32_t rv = t->reset_vector & ~1u;
    /* VTOR needs 512-byte alignment for 98 vectors (ARMv7-M VTOR, spec s5.2). */
    if (((t->vtor & 0x1FFu) != 0u) || (t->vtor != payload_lo)) {
        return HANDOFF_ERR_VTOR;
    }
    if ((t->initial_msp <= TSN_SRAM_BASE) || (t->initial_msp > TSN_BOOT_SHARE_BASE) ||
        ((t->initial_msp & 7u) != 0u)) {
        return HANDOFF_ERR_MSP;
    }
    if (((t->reset_vector & 1u) == 0u) || (rv < payload_lo) || (rv >= payload_hi)) {
        return HANDOFF_ERR_RESET;
    }
    return HANDOFF_OK;
}
