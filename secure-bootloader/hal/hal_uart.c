/* SPDX-License-Identifier: Apache-2.0 */
/*
 * USART2 on PA2/PA3 (AF7) for the COBS link, lean local code (ADR-13):
 * 115200 8N1 from APB1 = 42 MHz (16x oversampling, RM0090 s30.3.4), 921600
 * selectable at build time (SB-UART-01). Reception by the RXNE interrupt
 * into a 2 KB ring, so no byte is lost while SHA-256 or Ed25519 runs;
 * transmission is polled. During a flash erase the CPU stalls and the
 * interrupt cannot run, but the tester sends nothing while it waits for the
 * response (request-response), so nothing arrives then.
 *
 * SB-UART-04 asks for circular DMA; the interrupt ring meets its purpose at
 * 115200 in about 300 bytes instead of repo 1's 2.4 KB UART-plus-DMA
 * driver. HIL-06 checks 921600 on the board, where the trade-off is
 * re-measured.
 */
#include "bm_gpio.h"
#include "bm_regs.h"
#include "hal.h"

#ifndef TSN_UART_BAUD
#define TSN_UART_BAUD 115200u
#endif

#define USART_SR_ORE         (1u << 3)
#define USART_SR_RXNE        (1u << 5)
#define USART_SR_TC          (1u << 6)
#define USART_SR_TXE         (1u << 7)
#define USART_CR1_RE         (1u << 2)
#define USART_CR1_TE         (1u << 3)
#define USART_CR1_RXNEIE     (1u << 5)
#define USART_CR1_UE         (1u << 13)
#define RCC_APB1ENR_USART2EN (1u << 17)
#define USART2_IRQN          38u
#define NVIC_ISER1           (*(volatile uint32_t *)0xE000E104u)
#define RING                 2048u

extern uint32_t g_hal_hclk;

static uint8_t g_ring[RING];
static volatile uint32_t g_head, g_tail;
static void (*g_rx)(const uint8_t *d, size_t n, void *ctx);
static void *g_ctx;

void USART2_IRQHandler(void);
void USART2_IRQHandler(void)
{
    uint32_t sr = BM_RD(BM_USART2->SR);
    if ((sr & (USART_SR_RXNE | USART_SR_ORE)) != 0u) {
        uint8_t b = (uint8_t)BM_RD(BM_USART2->DR); /* also clears ORE */
        uint32_t next = (g_head + 1u) % RING;
        if (next != g_tail) {
            g_ring[g_head] = b;
            g_head = next;
        }
    }
}

void hal_uart_start(void (*rx)(const uint8_t *d, size_t n, void *ctx), void *ctx)
{
    g_rx = rx;
    g_ctx = ctx;
    BM_SET(BM_RCC->APB1ENR, RCC_APB1ENR_USART2EN);
    bm_gpio_port_clock(BM_PORT_A);
    for (uint8_t pin = 2u; pin <= 3u; pin++) {
        bm_gpio_cfg_t c = {
            BM_PORT_A, pin, BM_GPIO_MODE_AF, BM_GPIO_PUSHPULL, BM_GPIO_SPEED_HIGH, BM_GPIO_PULL_UP,
            7u,        1u};
        bm_err_t e = bm_gpio_config(&c);
        (void)e;
    }
    uint32_t pclk1 = g_hal_hclk / 4u;
    BM_WR(BM_USART2->BRR, (pclk1 + (TSN_UART_BAUD / 2u)) / TSN_UART_BAUD);
    BM_WR(BM_USART2->CR1, USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE);
    NVIC_ISER1 = 1u << (USART2_IRQN - 32u);
}

void hal_uart_write(const uint8_t *d, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        while ((BM_RD(BM_USART2->SR) & USART_SR_TXE) == 0u) {
        }
        BM_WR(BM_USART2->DR, d[i]);
    }
}

void hal_uart_poll(void)
{
    while (g_tail != g_head) {
        uint32_t head = g_head;
        uint32_t end = (head > g_tail) ? head : RING;
        if (g_rx != NULL) {
            g_rx(&g_ring[g_tail], end - g_tail, g_ctx);
        }
        g_tail = end % RING;
    }
}

bool hal_uart_tx_idle(void)
{
    return (BM_RD(BM_USART2->SR) & USART_SR_TC) != 0u;
}
