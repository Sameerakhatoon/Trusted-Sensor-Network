/* SPDX-License-Identifier: Apache-2.0 */
/*
 * FZ-04: libFuzzer on uds_on_request() with the full bootloader service
 * table over flashsim (SB-UDS-03, SB-QA-04). The input is a sequence of
 * requests, each prefixed by a two-byte length; the server starts in the
 * programming session half the time so the download path is reachable.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bootstate.h"
#include "flashsim.h"
#include "imgbuild.h"
#include "uds_boot.h"

static uint32_t t;
static uint32_t pnow(void *ctx)
{
    (void)ctx;
    return t;
}
static int psend(void *ctx, uds_link_t link, const uint8_t *d, size_t n)
{
    (void)ctx;
    (void)link;
    if ((n == 0u) || (n > UDS_MAX_PDU) || ((d[0] != 0x7Fu) && ((d[0] & 0x40u) == 0u))) {
        abort(); /* every response is positive (SID + 0x40) or 7F xx yy */
    }
    return 0;
}
static const uint8_t *bmap(void *ctx, uint32_t a)
{
    (void)ctx;
    return flashsim_ptr(a);
}
static uint32_t bvdd(void *ctx)
{
    (void)ctx;
    return 3000u;
}
static void brng(void *ctx, uint8_t *b, size_t n)
{
    (void)ctx;
    (void)memset(b, 0x42, n);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const uds_platform_t plat = {pnow, psend, NULL, NULL};
    static uint8_t roots[3][32];
    static uint8_t uid[12];
    static uds_boot_backend_t be;
    static uds_boot_t b;
    static uds_ctx_t c;
    static int once;
    if (!once) {
        imgb_test_roots(roots);
        once = 1;
    }
    flashsim_reset();
    (void)bs_init(flashsim_if());
    (void)memset(&be, 0, sizeof(be));
    be.flash = flashsim_if();
    be.map = bmap;
    be.vdd_mv = bvdd;
    be.rng = brng;
    be.uid = uid;
    imgb_policy(&be.base_policy, (const uint8_t(*)[32])roots);
    uds_boot_init(&b, &be);
    uds_init(&c, uds_boot_services, uds_boot_services_n, &plat, &b);
    t = 0u;
    if ((size > 0u) && ((data[0] & 1u) != 0u)) {
        c.session = UDS_SESSION_PROGRAMMING;
    }
    size_t off = 1u;
    while ((off + 2u) <= size) {
        size_t n = ((size_t)data[off] << 8 | data[off + 1u]) % (UDS_MAX_PDU + 1u);
        off += 2u;
        if (n > (size - off)) {
            n = size - off;
        }
        uds_on_request(&c, &data[off], n, UDS_LINK_UART, (n & 1u) != 0u);
        for (int i = 0; (i < 8) && c.pending; i++) {
            t += 100u;
            uds_tick(&c);
        }
        uds_boot_tick(&c);
        off += n;
    }
    return 0;
}
