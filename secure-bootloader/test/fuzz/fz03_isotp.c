/* SPDX-License-Identifier: Apache-2.0 */
/*
 * FZ-03: libFuzzer on ISO-TP reassembly (SB-ISO-04, SB-QA-04). The input
 * is a sequence of 11-byte records: a selector (physical, functional,
 * other ID, or "advance time and tick"), a DLC and 8 data bytes. Every
 * reassembled message must fit the 1,100-byte buffer.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "isotp.h"

static uint32_t t;
static uint32_t fnow(void *ctx)
{
    (void)ctx;
    return t;
}
static int fsend(void *ctx, const can_frame_t *f)
{
    (void)ctx;
    return (f->dlc == 8u) ? 0 : -1;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const can_if_t can = {fsend, NULL};
    static const clock_if_t clk = {fnow, NULL};
    static isotp_ctx_t c;
    isotp_cfg_t cfg = {0x7E0u, 0x7E8u, 0x7DFu, (uint8_t)(size & 3u), 0u, 0xCCu, 1000u, 1000u};
    t = 0u;
    isotp_init(&c, &cfg, &can, &clk);
    for (size_t off = 0u; (off + 11u) <= size; off += 11u) {
        can_frame_t f;
        uint8_t sel = data[off] & 3u;
        f.id = (sel == 0u) ? 0x7E0u : (sel == 1u) ? 0x7DFu : 0x123u;
        f.dlc = data[off + 1u] & 0x0Fu;
        (void)memcpy(f.data, &data[off + 2u], 8u);
        if (sel == 3u) {
            t += (uint32_t)data[off + 2u] * 10u;
            isotp_tick(&c);
            if ((data[off + 3u] & 1u) != 0u) {
                (void)isotp_send(&c, &data[off], size - off);
            }
            continue;
        }
        if (f.dlc > 8u) {
            f.dlc = 8u;
        }
        isotp_on_frame(&c, &f);
        const uint8_t *m;
        size_t n;
        if (isotp_rx_ready(&c, &m, &n, NULL) && ((n == 0u) || (n > ISOTP_MAX_PDU))) {
            abort();
        }
    }
    return 0;
}
