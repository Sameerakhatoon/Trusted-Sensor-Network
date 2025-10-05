/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Test-only protocol commands. In release images the table is empty and none
 * of these handlers is linked (ADR-012, BLD-REL-01).
 */
#include "test_cmds.h"

#include <string.h>

#include "bench_cmds.h"
#include "bm_app.h"
#include "bm_cpu.h"
#include "bm_crc.h"
#include "bm_dma.h"
#include "bm_exti.h"
#include "bm_flash.h"
#include "bm_gpio.h"
#include "bm_irq.h"
#include "bm_log.h"
#include "bm_mpu.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"
#include "bm_time.h"
#include "bm_uart.h"
#include "fault_inject.h"
#include "mb997.h"
#include "periph_cmds.h"

#if !BM_RELEASE

static volatile uint8_t s_pending_fault;
static volatile uint32_t s_dma_events;
static uint8_t s_dma_src[4096] __attribute__((section(".dma_bss"), aligned(4)));
static uint8_t s_dma_dst[4096] __attribute__((section(".dma_bss"), aligned(4)));
static uint32_t s_ccm_buf[16] __attribute__((section(".ccm_bss")));
static volatile uint32_t s_exti_hits;

static void dma_cb(bm_dma_event_t ev, void *ctx)
{
    (void)ctx;
    if (ev == BM_DMA_EV_DONE) {
        s_dma_events++;
    }
}

static void exti_cb(uint8_t line, void *ctx)
{
    (void)line;
    (void)ctx;
    s_exti_hits++;
}

/* GPIO_SET: port, pin, level. GPIO_GET: port, pin -> input level, output
 * level. Only pins configured as outputs by the board table may be driven. */
static bm_err_t cmd_gpio_set(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                             size_t *rl)
{
    (void)p;
    (void)h;
    (void)len;
    (void)r;
    *rl = 0U;
    if ((b[0] >= (uint8_t)BM_PORT_COUNT) || (b[1] > 15U)) {
        return BM_ERR_BADARG;
    }
    bm_gpio_write((bm_port_t)b[0], b[1], b[2] != 0U);
    return BM_OK;
}

static bm_err_t cmd_gpio_get(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                             size_t *rl)
{
    (void)p;
    (void)h;
    (void)len;
    if ((b[0] >= (uint8_t)BM_PORT_COUNT) || (b[1] > 15U)) {
        *rl = 0U;
        return BM_ERR_BADARG;
    }
    r[0] = bm_gpio_read((bm_port_t)b[0], b[1]) ? 1U : 0U;
    r[1] = bm_gpio_read_output((bm_port_t)b[0], b[1]) ? 1U : 0U;
    *rl = 2U;
    return BM_OK;
}

/* FAULT_INJECT: kind. The reply goes out first; the fault happens on the
 * next main-loop pass after the UART has drained. */
static bm_err_t cmd_fault_inject(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                                 size_t *rl)
{
    (void)p;
    (void)h;
    (void)len;
    (void)r;
    *rl = 0U;
    if ((b[0] < (uint8_t)BM_FI_NULL_READ) || (b[0] > (uint8_t)BM_FI_HANG)) {
        return BM_ERR_BADARG;
    }
    s_pending_fault = b[0];
    return BM_OK;
}

static bm_err_t run_dma_m2m(uint8_t *r, size_t *rl)
{
    for (uint32_t i = 0U; i < sizeof s_dma_src; i++) {
        s_dma_src[i] = (uint8_t)((i * 7U) + 3U);
    }
    (void)memset(s_dma_dst, 0, sizeof s_dma_dst);
    const bm_dma_cfg_t c = {.ctrl = 2U,
                            .stream = 1U,
                            .channel = 0U,
                            .dir = BM_DMA_M2M,
                            .circular = false,
                            .minc = true,
                            .pinc = true,
                            .psize = 4U,
                            .msize = 4U,
                            .priority = 1U,
                            .half_irq = false};
    const uint32_t before = s_dma_events;
    bm_err_t err = bm_dma_config(&c, s_dma_src, s_dma_dst, (uint16_t)(sizeof s_dma_src / 4U), dma_cb, NULL);
    if (err == BM_OK) {
        err = bm_dma_irq_enable(2U, 1U, BM_PRIO_TEST);
    }
    if (err == BM_OK) {
        err = bm_dma_start(2U, 1U);
    }
    const uint32_t t0 = bm_time_ms();
    while ((err == BM_OK) && (s_dma_events == before) && !bm_deadline_passed(t0, 100U, bm_time_ms())) {
    }
    const bool equal = memcmp(s_dma_src, s_dma_dst, sizeof s_dma_src) == 0;
    r[0] = equal ? 1U : 0U;
    bm_put_le32(&r[1], s_dma_events - before);
    *rl = 5U;
    if (err != BM_OK) {
        return err;
    }
    return equal ? BM_OK : BM_ERR_HW;
}

static bm_err_t run_dma_circ(uint8_t *r, size_t *rl)
{
    const bm_dma_cfg_t c = {.ctrl = 2U,
                            .stream = 1U,
                            .channel = 0U,
                            .dir = BM_DMA_P2M,
                            .circular = true,
                            .minc = true,
                            .pinc = false,
                            .psize = 4U,
                            .msize = 4U,
                            .priority = 0U,
                            .half_irq = true};
    /* Peripheral side: the CRC data register, never started. */
    const bm_err_t err = bm_dma_config(&c, &BM_CRC->DR, s_dma_dst, 4U, NULL, NULL);
    r[0] = (uint8_t)(int8_t)err;
    *rl = 1U;
    return BM_OK; /* the result byte carries BM_OK or BM_ERR_HW */
}

static bm_err_t cmd_test_run(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                             size_t *rl)
{
    (void)p;
    (void)h;
    (void)len;
    *rl = 0U;
    switch (b[0]) {
    case BM_TR_DMA_M2M:
        return run_dma_m2m(r, rl);
    case BM_TR_CRC_HW: {
        uint32_t crc = 0U;
        const bm_err_t err = bm_crc_hw_bytes_be((const uint8_t *)"123456789", 9U, &crc);
        bm_put_le32(r, crc);
        *rl = 4U;
        return (err != BM_OK) ? err : ((crc == 0x0376E6E7UL) ? BM_OK : BM_ERR_CRC);
    }
    case BM_TR_DMA_CIRC:
        return run_dma_circ(r, rl);
    case BM_TR_DELAY_US: {
        const uint32_t us = (len >= 5U) ? bm_get_le32(&b[1]) : 100U;
        const uint32_t c0 = bm_dwt_cycles();
        bm_delay_us(us);
        const uint32_t c1 = bm_dwt_cycles();
        bm_put_le32(r, c1 - c0);
        *rl = 4U;
        return BM_OK;
    }
    case BM_TR_DMA_BADADDR: {
        const bm_dma_cfg_t c = {.ctrl = 2U,
                                .stream = 1U,
                                .channel = 0U,
                                .dir = BM_DMA_M2M,
                                .minc = true,
                                .pinc = true,
                                .psize = 4U,
                                .msize = 4U};
        const bm_err_t err = bm_dma_config(&c, s_dma_src, s_ccm_buf, 4U, NULL, NULL);
        r[0] = (uint8_t)(int8_t)err;
        *rl = 1U;
        return (err == BM_ERR_BADADDR) ? BM_OK : BM_ERR_STATE;
    }
    case BM_TR_TIME:
        bm_put_le32(r, bm_time_ms());
        bm_put_le32(&r[4], bm_time_us());
        *rl = 8U;
        return BM_OK;
    case BM_TR_GPIO_LOCK: {
        /* PE10 (trace pin TP3) is locked after configuration as output. */
        bm_ignore(bm_gpio_config(bm_board_pin(BM_PIN_TP3)));
        const bm_err_t err = bm_gpio_lock(BM_PORT_E, (uint16_t)BM_BIT(10));
        r[0] = (uint8_t)(int8_t)err;
        bm_put_le32(&r[1], BM_RD(BM_GPIO_REGS(BM_PORT_E)->LCKR));
        *rl = 5U;
        return err;
    }
    case BM_TR_LOG_FLOOD: {
        /* Logging from an ISR (the EXTI software trigger) faster than the UART
         * drains: records are dropped and counted, nothing blocks. */
        bm_log_stats_t s0;
        bm_log_stats_t s1;
        bm_log_get_stats(&s0);
        bm_ignore(bm_nvic_enable(BM_IRQ_TIM6_DAC, BM_PRIO_TEST));
        bm_uart_tx_hold(true);
        for (uint32_t i = 0U; i < 400U; i++) {
            bm_nvic_set_pending(BM_IRQ_TIM6_DAC);
            bm_dsb();
            bm_isb();
        }
        bm_log_get_stats(&s1);
        bm_uart_tx_hold(false);
        bm_put_le32(r, s1.emitted - s0.emitted);
        bm_put_le32(&r[4], s1.dropped - s0.dropped);
        *rl = 8U;
        return BM_OK;
    }
    case BM_TR_EXTI_SW: {
        const uint32_t before = s_exti_hits;
        bm_exti_software_trigger(4U);
        bm_dsb();
        bm_put_le32(r, s_exti_hits - before);
        *rl = 4U;
        return (s_exti_hits != before) ? BM_OK : BM_ERR_HW;
    }
    case BM_TR_LOG_REPLAY: {
        const uint32_t n =
            bm_log_replay(&((const uint8_t *)BM_PERIPH(uint8_t, BM_BKPSRAM_BASE_ADDR))[0x500], 0x800U, NULL, NULL);
        bm_put_le32(r, n);
        *rl = 4U;
        return BM_OK;
    }
    case BM_TR_BUTTON:
        r[0] = bm_button_pressed() ? 1U : 0U;
        bm_put_le32(&r[1], bm_button_press_count());
        *rl = 5U;
        return BM_OK;
    case BM_TR_MPU_REGIONS:
        for (uint8_t i = 0U; i < 8U; i++) {
            bm_mpu_region_t reg;
            bm_mpu_read_region(i, &reg);
            bm_put_le32(&r[i * 8U], reg.rbar);
            bm_put_le32(&r[(i * 8U) + 4U], reg.rasr);
        }
        *rl = 64U;
        return bm_mpu_enabled() ? BM_OK : BM_ERR_STATE;
    case BM_TR_UART_BURST: {
        /* Unsolicited frames of type 0x23: index (2) and 240 pattern bytes,
         * queued through the TX ring as fast as it drains (RN-UART-02). */
        const uint32_t total = (len >= 5U) ? bm_get_le32(&b[1]) : 65536U;
        uint8_t body[242];
        uint32_t sent = 0U;
        uint16_t idx = 0U;
        while (sent < total) {
            const uint32_t n = ((total - sent) > 240U) ? 240U : (total - sent);
            bm_put_le16(body, idx);
            for (uint32_t k = 0U; k < n; k++) {
                body[2U + k] = (uint8_t)(sent + k);
            }
            const uint32_t t0 = bm_time_ms();
            while (bm_proto_send(p, 0x23U, 0U, BM_PROTO_FLAG_UNSOLICITED, body, n + 2U) != BM_OK) {
                if (bm_deadline_passed(t0, 500U, bm_time_ms())) {
                    bm_put_le32(r, sent);
                    *rl = 4U;
                    return BM_ERR_TIMEOUT;
                }
            }
            sent += n;
            idx++;
        }
        bm_put_le32(r, sent);
        *rl = 4U;
        return BM_OK;
    }
    default:
        if (bm_bench_serves(b[0])) {
            return bm_bench_test_run(b[0], b, len, r, rl);
        }
        return bm_periph_test_run(b[0], b, len, r, rl);
    }
}

/* FLASH_TEST: op, then arguments. Only sector 11 is accepted.
 *   1 erase sector 11                      -> erase time in us (4)
 *   2 program n words of a pattern (n: 2)  -> words written (4)
 *   3 hardware CRC over n words            -> crc (4)
 *   4 is the sector erased                 -> 0 or 1 */
static bm_err_t cmd_flash_test(bm_proto_t *p, const bm_proto_hdr_t *h, const uint8_t *b, size_t len, uint8_t *r,
                               size_t *rl)
{
    (void)p;
    (void)h;
    const uint32_t base = bm_flash_sector_addr(BM_FLASH_TEST_SECTOR);
    *rl = 0U;
    bm_flash_stats_t st;
    switch (b[0]) {
    case 1U: {
        const bm_err_t err = bm_flash_erase_sector(BM_FLASH_TEST_SECTOR);
        bm_flash_get_stats(&st);
        bm_put_le32(r, st.last_erase_us);
        *rl = 4U;
        return err;
    }
    case 2U: {
        const uint32_t n = (len >= 3U) ? bm_get_le16(&b[1]) : 64U;
        bm_err_t err = BM_OK;
        uint32_t i = 0U;
        for (; (i < n) && (err == BM_OK); i++) {
            const uint32_t w = 0xA5000000UL | i;
            err = bm_flash_program(base + (i * 4U), &w, 4U);
        }
        bm_put_le32(r, (err == BM_OK) ? i : (i - 1U));
        *rl = 4U;
        return err;
    }
    case 3U: {
        const uint32_t n = (len >= 3U) ? bm_get_le16(&b[1]) : 64U;
        uint32_t crc = 0U;
        const bm_err_t err = bm_flash_crc32_hw(base, n * 4U, &crc);
        bm_put_le32(r, crc);
        *rl = 4U;
        return err;
    }
    case 4U:
        r[0] = bm_flash_is_erased(base, bm_flash_sector_size(BM_FLASH_TEST_SECTOR)) ? 1U : 0U;
        *rl = 1U;
        return BM_OK;
    default:
        return BM_ERR_BADARG;
    }
}

/* Interrupt used by the log flood test: pended from software through the
 * NVIC, so the test does not depend on EXTI software triggers. */
void TIM6_DAC_IRQHandler(void);
void TIM6_DAC_IRQHandler(void)
{
    s_exti_hits++;
    BM_LOG(BM_LOG_INFO, "isr flood %d", (int32_t)s_exti_hits);
}

static void log_isr_cb(uint8_t line, void *ctx)
{
    (void)ctx;
    exti_cb(line, NULL);
    BM_LOG(BM_LOG_DEBUG, "isr log %d", (int32_t)s_exti_hits);
    BM_LOG(BM_LOG_INFO, "exti line %d hit %d", (int32_t)line, (int32_t)s_exti_hits);
}

bm_err_t bm_test_agent_exti_restore(void)
{
    /* EXTI line 4 on port E (PE4, unused): software-triggered test line. */
    bm_err_t err = bm_exti_config(4U, BM_PORT_E, BM_EXTI_RISING, log_isr_cb, NULL);
    if (err == BM_OK) {
        err = bm_exti_irq_enable(4U, BM_PRIO_TEST);
    }
    return err;
}

void bm_test_agent_init(void)
{
    static const bm_flash_range_t none[1] = {{0U, 0U}};
    bm_ignore(bm_flash_init(none, 0U));
    bm_ignore(bm_test_agent_exti_restore());
    bm_ignore(bm_button_init());
    bm_periph_init();
    bm_bench_init();
}

void bm_test_agent_poll(void)
{
    const uint8_t f = s_pending_fault;
    bm_periph_poll();
    bm_bench_poll();
    if (f != 0U) {
        s_pending_fault = 0U;
        bm_ignore(bm_uart_flush(20U));
        bm_fi_inject((bm_fi_kind_t)f);
    }
}

const bm_proto_cmd_t g_bm_test_cmds[] = {
    {BM_PT_GPIO_SET, 3U, false, cmd_gpio_set},         {BM_PT_GPIO_GET, 2U, false, cmd_gpio_get},
    {BM_PT_FAULT_INJECT, 1U, false, cmd_fault_inject}, {BM_PT_TEST_RUN, 1U, false, cmd_test_run},
    {BM_PT_FLASH_TEST, 1U, false, cmd_flash_test},
};
const uint32_t g_bm_test_cmd_count = sizeof g_bm_test_cmds / sizeof g_bm_test_cmds[0];

#else /* release image: no test commands */

const bm_proto_cmd_t g_bm_test_cmds[1] = {{0U, 0U, false, NULL}};
const uint32_t g_bm_test_cmd_count = 0U;

void bm_test_agent_init(void)
{
}

void bm_test_agent_poll(void)
{
}

#endif
