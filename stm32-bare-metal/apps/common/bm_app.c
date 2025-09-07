/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_app.h"

#include <stdarg.h>
#include <string.h>

#include "bm_bkp_map.h"
#include "bm_clock.h"
#include "bm_cpu.h"
#include "bm_diag.h"
#include "bm_dma.h"
#include "bm_fmt.h"
#include "bm_gpio.h"
#include "bm_log.h"
#include "bm_mpu.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"
#include "bm_time.h"
#include "bm_uart.h"
#include "mb997.h"

#ifndef BM_VERSION_STRING
#define BM_VERSION_STRING "unknown"
#endif

bm_proto_t g_bm_proto;
uint8_t g_bm_app_acc_type;
uint8_t g_bm_app_rtc_src;

#define MAX_CMDS 48U
static bm_proto_cmd_t s_cmds[MAX_CMDS];

static void uart_rx(const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    bm_proto_rx_bytes(&g_bm_proto, data, len);
}

static bm_err_t log_sink(const uint8_t *record, size_t len)
{
    return bm_proto_send(&g_bm_proto, BM_PT_LOG, 0U, BM_PROTO_FLAG_UNSOLICITED, record, len);
}

static void uart_poll_hook(uint32_t now_ms)
{
    (void)now_ms;
    bm_uart_poll();
}

void bm_app_print(const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    size_t n = bm_vfmt(line, sizeof line - 1U, fmt, ap);
    va_end(ap);
    if (n > sizeof line - 2U) {
        n = sizeof line - 2U;
    }
    line[n++] = '\0'; /* frame delimiter for the host's decoder */
    (void)bm_uart_write(line, n);
}

static void board_pins(void)
{
    uint16_t used[BM_PORT_COUNT] = {0};
    for (uint32_t i = 0U; i < (uint32_t)BM_PIN_COUNT; i++) {
        const bm_gpio_cfg_t *c = bm_board_pin((bm_pin_id_t)i);
        used[c->port] |= (uint16_t)BM_BIT(c->pin);
    }
    /* Console first, the rest as each driver needs them; unused pins analog
     * (BM-GPIO-03). */
    bm_ignore(bm_gpio_config(bm_board_pin(BM_PIN_USART2_TX)));
    bm_ignore(bm_gpio_config(bm_board_pin(BM_PIN_USART2_RX)));
    bm_ignore(bm_gpio_config(bm_board_pin(BM_PIN_CS43L22_RESET)));
    for (uint32_t p = 0U; p < (uint32_t)BM_PORT_E + 1U; p++) {
        bm_gpio_park_unused((bm_port_t)p, used[p]);
    }
}

bm_err_t bm_app_init(const bm_app_cfg_t *cfg)
{
    bm_nvic_init();
    bm_diag_enable_traps(BM_DEBUG_FEATURES != 0);
    board_pins();
    bm_err_t err = bm_time_init();
    const bm_err_t derr = bm_diag_init();
    if (err == BM_OK) {
        err = bm_mpu_init(NULL); /* NULL guard, XN RAM, stack guard (BM-MPU-01) */
    }

    uint32_t n = 0U;
    for (uint32_t i = 0U; (i < g_bm_core_cmd_count) && (n < MAX_CMDS); i++) {
        s_cmds[n++] = g_bm_core_cmds[i];
    }
    for (uint32_t i = 0U; (cfg != NULL) && (i < cfg->n_extra) && (n < MAX_CMDS); i++) {
        s_cmds[n++] = cfg->extra_cmds[i];
    }
    bm_proto_init(&g_bm_proto, s_cmds, n, bm_uart_write);

    const bm_uart_cfg_t ucfg = {.baud = ((cfg != NULL) && (cfg->baud != 0U)) ? cfg->baud : BM_UART_DEFAULT_BAUD};
    if (err == BM_OK) {
        err = bm_uart_init(&ucfg, uart_rx, NULL);
    }
    if (err == BM_OK) {
        err = bm_time_add_hook(uart_poll_hook);
    }
    bm_log_init(log_sink, &((uint8_t *)BM_PERIPH(uint8_t, BM_BKPSRAM_BASE_ADDR))[BM_BKPSRAM_LOG_OFF],
                BM_BKPSRAM_LOG_LEN);

    /* Boot banner (RN-BOOT-01, BM-STA-05, BM-RST-05). */
    const uint8_t *id = bm_diag_build_id();
    const bm_diag_boot_t *b = bm_diag_boot();
    const uint32_t idcode = bm_sys_idcode();
    bm_app_print("\r\nstm32-bare-metal %s build %02x%02x%02x%02x%02x%02x%02x%02x dev %03x rev %04x reset %s csr "
                 "%08x clk %u boot %u crashes %u%s\r\n",
                 BM_VERSION_STRING, id[0], id[1], id[2], id[3], id[4], id[5], id[6], id[7], (unsigned)(idcode & 0xFFFU),
                 (unsigned)(idcode >> 16), bm_reset_cause_name(b->cause), (unsigned)b->raw_csr,
                 (unsigned)bm_clock_status(), (unsigned)b->boot_count, (unsigned)b->crash_count,
                 b->safe_mode ? " SAFE-MODE" : "");
    BM_LOG(BM_LOG_INFO, "boot reset=%d csr=%x sw=%d crashes=%d", (int32_t)b->cause, b->raw_csr, (int32_t)b->sw_reason,
           (int32_t)b->crash_count);
    if (derr != BM_OK) {
        BM_LOG(BM_LOG_WARN, "crash ring store failed %d", (int32_t)derr);
    }
    bm_irq_enable();
    return err;
}

void bm_app_poll(void)
{
    bm_time_poll();
    bm_proto_poll(&g_bm_proto);
}
