/* SPDX-License-Identifier: Apache-2.0 */
#include "links.h"

#include <string.h>

#include "hal.h"
#include "isotp.h"
#include "uart_link.h"

#ifndef TSN_UART_TRANSPORT
#define TSN_UART_TRANSPORT 1
#endif

static isotp_ctx_t g_isotp;
#if TSN_UART_TRANSPORT
static uart_link_t g_uart;
#endif
static links_req_cb_t g_cb;
static void *g_ctx;

static uint32_t clk_now(void *ctx)
{
    (void)ctx;
    return hal_ms();
}

static const clock_if_t k_clk = {clk_now, NULL};

#if TSN_UART_TRANSPORT
static void uart_tx(const uint8_t *d, size_t n, void *ctx)
{
    (void)ctx;
    hal_uart_write(d, n);
}

static void uart_frame(uint8_t type, const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    if ((type == LINK_TYPE_UDS) && (len > 0u) && (g_cb != NULL)) {
        g_cb(data, len, UDS_LINK_UART, false, g_ctx);
    }
}

static void uart_bytes(const uint8_t *d, size_t n, void *ctx)
{
    (void)ctx;
    uart_link_feed(&g_uart, d, n);
}
#endif

void links_init(uint8_t node_index, links_req_cb_t cb, void *ctx)
{
    isotp_cfg_t cfg;
    cfg.rx_id = 0x7E0u + node_index;
    cfg.tx_id = 0x7E8u + node_index;
    cfg.func_id = 0x7DFu;
    cfg.bs = 0u;
    cfg.stmin = 0u;
    cfg.pad = 0xCCu;
    cfg.n_bs_ms = 1000u;
    cfg.n_cr_ms = 1000u;
    g_cb = cb;
    g_ctx = ctx;
    isotp_init(&g_isotp, &cfg, hal_can_if(), &k_clk);
#if TSN_UART_TRANSPORT
    uart_link_init(&g_uart, uart_frame, uart_tx, NULL);
    hal_uart_start(uart_bytes, NULL);
#endif
    hal_can_start(cfg.rx_id, cfg.func_id);
}

void links_poll(void)
{
    can_frame_t f;
    const uint8_t *m;
    size_t n;
    bool functional;
#if TSN_UART_TRANSPORT
    hal_uart_poll();
#endif
    while (hal_can_rx(&f)) {
        isotp_on_frame(&g_isotp, &f);
    }
    isotp_tick(&g_isotp);
    if (isotp_rx_ready(&g_isotp, &m, &n, &functional) && (g_cb != NULL)) {
        g_cb(m, n, UDS_LINK_CAN, functional, g_ctx);
    }
}

int links_send(uds_link_t link, const uint8_t *d, size_t n)
{
    int rc = -1;
    if (link == UDS_LINK_CAN) {
        for (uint32_t i = 0u; i < 100u; i++) {
            rc = isotp_send(&g_isotp, d, n);
            if (rc != -2) {
                break;
            }
            isotp_tick(&g_isotp); /* finish the previous multi-frame first */
            links_poll();
        }
    } else {
#if TSN_UART_TRANSPORT
        rc = uart_link_send(&g_uart, LINK_TYPE_UDS, d, n);
#endif
    }
    return rc;
}

void links_log(const char *s)
{
#if TSN_UART_TRANSPORT
    (void)uart_link_send(&g_uart, LINK_TYPE_LOG, (const uint8_t *)s, strlen(s));
#else
    (void)s;
#endif
}

void links_banner(const uint8_t *d, size_t n)
{
#if TSN_UART_TRANSPORT
    (void)uart_link_send(&g_uart, LINK_TYPE_BANNER, d, n);
#else
    (void)d;
    (void)n;
#endif
}

bool links_tx_idle(void)
{
#if TSN_UART_TRANSPORT
    return isotp_tx_idle(&g_isotp) && hal_can_tx_idle() && hal_uart_tx_idle();
#else
    return isotp_tx_idle(&g_isotp) && hal_can_tx_idle();
#endif
}

uint32_t links_isotp_overruns(void)
{
    return g_isotp.stats.rx_overflow + hal_can_overruns();
}

uint32_t links_cobs_discards(void)
{
#if TSN_UART_TRANSPORT
    return g_uart.discards;
#else
    return 0u;
#endif
}
