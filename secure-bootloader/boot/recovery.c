/* SPDX-License-Identifier: Apache-2.0 */
#include "recovery.h"

#include <string.h>

#include "boot_cfg.h"
#include "boot_fsm.h"
#include "hal.h"
#include "links.h"
#include "uds_server.h"

static uds_ctx_t g_uds;
static uds_boot_t g_boot;
static uint32_t g_last_activity;

static uint32_t p_now(void *ctx)
{
    (void)ctx;
    return hal_ms();
}

static int p_send(void *ctx, uds_link_t link, const uint8_t *d, size_t n)
{
    (void)ctx;
    return links_send(link, d, n);
}

static void p_session(void *ctx, uint8_t s)
{
    (void)ctx;
    uds_boot_on_session(&g_uds, s);
}

static const uds_platform_t k_plat = {p_now, p_send, p_session, NULL};

static void on_request(const uint8_t *req, size_t len, uds_link_t link, bool functional, void *ctx)
{
    (void)ctx;
    g_last_activity = hal_ms();
    uds_on_request(&g_uds, req, len, link, functional);
}

static size_t put_hex(uint8_t *o, const uint8_t *b, size_t n)
{
    static const char hx[] = "0123456789ABCDEF";
    for (size_t i = 0u; i < n; i++) {
        o[2u * i] = (uint8_t)hx[b[i] >> 4];
        o[2u * i + 1u] = (uint8_t)hx[b[i] & 0x0Fu];
    }
    return 2u * n;
}

/* Banner (SB-REC-05): "TSNBL" + version (3 bytes) + UID hex + mode + reason. */
static void banner(const recovery_args_t *a, const uds_boot_backend_t *be)
{
    uint8_t b[64];
    size_t n = 0u;
    (void)memcpy(b, "TSNBL ", 6u);
    n = 6u;
    b[n++] = (uint8_t)('0' + TSN_BL_VERSION_MAJOR);
    b[n++] = (uint8_t)'.';
    b[n++] = (uint8_t)('0' + TSN_BL_VERSION_MINOR);
    b[n++] = (uint8_t)'.';
    b[n++] = (uint8_t)('0' + TSN_BL_VERSION_PATCH);
    (void)memcpy(&b[n], " UID=", 5u);
    n += 5u;
    n += put_hex(&b[n], be->uid, 12u);
    (void)memcpy(&b[n], " MODE=1 REASON=", 15u);
    n += 15u;
    b[n++] = (uint8_t)('0' + a->reason);
    links_banner(b, n);
}

_Noreturn void recovery_run(const recovery_args_t *a, uds_boot_backend_t *be)
{
    uint32_t blink = hal_ms();
    bool led = false;
    be->recovery_reason = a->reason;
    uds_boot_init(&g_boot, be);
    uds_init(&g_uds, uds_boot_services, uds_boot_services_n, &k_plat, &g_boot);
    links_init(bs_node_index(), on_request, NULL);
    banner(a, be);
    g_last_activity = hal_ms();
    if ((a->first_req != NULL) && (a->first_len > 0u)) {
        uds_on_request(&g_uds, a->first_req, a->first_len, a->first_link, false);
    }
    for (;;) {
        hal_iwdg_kick(); /* SB-WDG-01: in the recovery main loop */
        links_poll();
        uds_tick(&g_uds);
        uds_boot_tick(&g_uds);
        hal_led(LED_BLUE, g_uds.session == UDS_SESSION_PROGRAMMING);
        if ((hal_ms() - blink) >= 250u) { /* 2 Hz */
            blink = hal_ms();
            led = !led;
            hal_led(LED_RED, led);
        }
        if (a->image_bootable && (a->reason != REC_NO_IMAGE) &&
            ((hal_ms() - g_last_activity) >= TSN_RECOVERY_IDLE_MS) && !g_uds.pending) {
            hal_reset();
        }
    }
}
