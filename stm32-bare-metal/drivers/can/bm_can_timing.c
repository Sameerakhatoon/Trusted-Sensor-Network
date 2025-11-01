/* SPDX-License-Identifier: Apache-2.0 */
/*
 * bxCAN bit timing calculator (BM-CAN-03). Pure code with no register
 * access, kept apart from the driver so the host tests can hold it to the
 * pure-module coverage gate (BM-STD-04).
 */
#include <stdbool.h>
#include <stdint.h>

#include "bm_can.h"

bm_err_t bm_can_timing(uint32_t clk_hz, uint32_t bitrate, uint16_t sp_permille, bm_can_timing_t *out)
{
    if ((bitrate == 0U) || (out == NULL) || (sp_permille >= 1000U)) {
        return BM_ERR_BADARG;
    }
    bool found = false;
    uint32_t best_err = 0xFFFFFFFFUL;
    for (uint32_t brp = 1U; brp <= 1024U; brp++) {
        /* 64-bit: bitrate x BRP passes 2^32 above 4 Mbit/s and must not
         * wrap to a zero divisor. */
        const uint64_t div = (uint64_t)bitrate * brp;
        if (((uint64_t)clk_hz % div) != 0U) {
            continue;
        }
        const uint32_t tq = (uint32_t)((uint64_t)clk_hz / div);
        if ((tq < 8U) || (tq > 25U)) {
            continue;
        }
        for (uint32_t bs2 = 1U; bs2 <= 8U; bs2++) {
            const uint32_t bs1 = tq - 1U - bs2;
            if ((bs1 < 1U) || (bs1 > 16U)) {
                continue;
            }
            const uint32_t sp = ((1U + bs1) * 1000U) / tq;
            const uint32_t err = (sp > sp_permille) ? (sp - sp_permille) : (sp_permille - sp);
            if (!found || (err < best_err) || ((err == best_err) && (tq > (1U + out->bs1 + out->bs2)))) {
                found = true;
                best_err = err;
                out->brp = (uint16_t)brp;
                out->bs1 = (uint8_t)bs1;
                out->bs2 = (uint8_t)bs2;
                out->sjw = 1U;
                out->sp_permille = (uint16_t)sp;
            }
        }
    }
    if (!found) {
        return BM_ERR_RANGE;
    }
    /* BTR fields hold value minus one (RM0090 CAN_BTR). */
    out->btr = ((uint32_t)out->brp - 1U) | (((uint32_t)out->bs1 - 1U) << 16) | (((uint32_t)out->bs2 - 1U) << 20) |
               (((uint32_t)out->sjw - 1U) << 24);
    return BM_OK;
}
