/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_exti.h"

#include "bm_cpu.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"

#define LINE_UNMAPPED 0xFFU

static uint8_t s_port[16] = {LINE_UNMAPPED, LINE_UNMAPPED, LINE_UNMAPPED, LINE_UNMAPPED, LINE_UNMAPPED, LINE_UNMAPPED,
                             LINE_UNMAPPED, LINE_UNMAPPED, LINE_UNMAPPED, LINE_UNMAPPED, LINE_UNMAPPED, LINE_UNMAPPED,
                             LINE_UNMAPPED, LINE_UNMAPPED, LINE_UNMAPPED, LINE_UNMAPPED};
static bm_exti_cb_t s_cb[16];
static void *s_ctx[16];
static volatile uint32_t s_count[16];
/* Lines to serve once without a PR bit (a latched edge missed while the
 * line was lent out); set by bm_exti_restore(), consumed by dispatch. */
static volatile uint32_t s_soft_pending;

static void set_edges(uint8_t line, bm_exti_edge_t edge)
{
    const uint32_t bit = BM_BIT(line);
    if (((uint32_t)edge & (uint32_t)BM_EXTI_RISING) != 0U) {
        BM_SET(BM_EXTI->RTSR, bit);
    } else {
        BM_CLR(BM_EXTI->RTSR, bit);
    }
    if (((uint32_t)edge & (uint32_t)BM_EXTI_FALLING) != 0U) {
        BM_SET(BM_EXTI->FTSR, bit);
    } else {
        BM_CLR(BM_EXTI->FTSR, bit);
    }
}

bm_err_t bm_exti_config(uint8_t line, bm_port_t port, bm_exti_edge_t edge, bm_exti_cb_t cb, void *ctx)
{
    if ((line > 15U) || ((uint32_t)port >= (uint32_t)BM_PORT_COUNT) || ((uint32_t)edge == 0U) ||
        ((uint32_t)edge > 3U)) {
        return BM_ERR_BADARG;
    }
    if ((s_port[line] != LINE_UNMAPPED) && (s_port[line] != (uint8_t)port)) {
        return BM_ERR_BUSY;
    }
    bm_rcc_enable(&BM_RCC->APB2ENR, BM_RCC_APB2ENR_SYSCFGEN);

    BM_CLR(BM_EXTI->IMR, BM_BIT(line));
    const uint32_t idx = line / 4U;
    const uint32_t shift = (line % 4U) * 4U;
    BM_MOD(BM_SYSCFG->EXTICR[idx], 0xFUL << shift, (uint32_t)port << shift);
    s_port[line] = (uint8_t)port;
    s_cb[line] = cb;
    s_ctx[line] = ctx;
    set_edges(line, edge);
    BM_WR(BM_EXTI->PR, BM_BIT(line)); /* clear a stale pending bit by writing 1 */
    BM_SET(BM_EXTI->IMR, BM_BIT(line));
    return BM_OK;
}

bm_err_t bm_exti_config_internal(uint8_t line, bm_exti_edge_t edge)
{
    if (((line != BM_EXTI_LINE_PVD) && (line != BM_EXTI_LINE_RTC_ALARM) && (line != BM_EXTI_LINE_RTC_WKUP)) ||
        ((uint32_t)edge == 0U) || ((uint32_t)edge > 3U)) {
        return BM_ERR_BADARG;
    }
    set_edges(line, edge);
    BM_WR(BM_EXTI->PR, BM_BIT(line));
    BM_SET(BM_EXTI->IMR, BM_BIT(line));
    return BM_OK;
}

static int line_irq(uint8_t line)
{
    if (line <= 4U) {
        return (int)BM_IRQ_EXTI0 + (int)line;
    }
    if (line <= 9U) {
        return (int)BM_IRQ_EXTI9_5;
    }
    if (line <= 15U) {
        return (int)BM_IRQ_EXTI15_10;
    }
    if (line == BM_EXTI_LINE_PVD) {
        return (int)BM_IRQ_PVD;
    }
    if (line == BM_EXTI_LINE_RTC_ALARM) {
        return (int)BM_IRQ_RTC_Alarm;
    }
    if (line == BM_EXTI_LINE_RTC_WKUP) {
        return (int)BM_IRQ_RTC_WKUP;
    }
    return -100;
}

bm_err_t bm_exti_irq_enable(uint8_t line, uint8_t level)
{
    const int irq = line_irq(line);
    if (irq == -100) {
        return BM_ERR_BADARG;
    }
    return bm_nvic_enable(irq, level);
}

void bm_exti_mask(uint8_t line)
{
    if (line < 23U) {
        BM_CLR(BM_EXTI->IMR, BM_BIT(line));
    }
}

void bm_exti_release(uint8_t line)
{
    if (line < 16U) {
        bm_exti_mask(line);
        s_port[line] = LINE_UNMAPPED;
        s_cb[line] = 0;
    }
}

static bm_exti_edge_t edges_of(uint8_t line)
{
    const uint32_t bit = BM_BIT(line);
    uint32_t e = 0U;
    if ((BM_RD(BM_EXTI->RTSR) & bit) != 0U) {
        e |= (uint32_t)BM_EXTI_RISING;
    }
    if ((BM_RD(BM_EXTI->FTSR) & bit) != 0U) {
        e |= (uint32_t)BM_EXTI_FALLING;
    }
    return (bm_exti_edge_t)e;
}

bm_err_t bm_exti_handover(uint8_t line, bm_port_t port, bm_exti_edge_t edge, bm_exti_owner_t *saved)
{
    if ((saved == NULL) || (line > 15U)) {
        return BM_ERR_BADARG;
    }
    saved->line = line;
    saved->port = s_port[line];
    saved->edge = edges_of(line);
    saved->unmasked = (BM_RD(BM_EXTI->IMR) & BM_BIT(line)) != 0U;
    saved->cb = s_cb[line];
    saved->ctx = s_ctx[line];
    s_port[line] = LINE_UNMAPPED; /* the lender agreed: no BUSY for this one */
    const bm_err_t err = bm_exti_config(line, port, edge, NULL, NULL);
    if (err != BM_OK) {
        bm_exti_restore(saved);
    }
    return err;
}

void bm_exti_restore(const bm_exti_owner_t *saved)
{
    const uint8_t line = saved->line;
    BM_CLR(BM_EXTI->IMR, BM_BIT(line));
    BM_WR(BM_EXTI->PR, BM_BIT(line)); /* the borrower's edge is not the owner's */
    if (saved->port == LINE_UNMAPPED) {
        s_port[line] = LINE_UNMAPPED;
        s_cb[line] = 0;
        s_ctx[line] = NULL;
        return;
    }
    const uint32_t idx = line / 4U;
    const uint32_t shift = (line % 4U) * 4U;
    BM_MOD(BM_SYSCFG->EXTICR[idx], 0xFUL << shift, (uint32_t)saved->port << shift);
    s_port[line] = saved->port;
    s_cb[line] = saved->cb;
    s_ctx[line] = saved->ctx;
    if ((uint32_t)saved->edge != 0U) {
        set_edges(line, saved->edge);
    }
    if (saved->unmasked) {
        BM_SET(BM_EXTI->IMR, BM_BIT(line));
        bm_exti_replay_active(BM_BIT(line));
    }
}

void bm_exti_pend_soft(uint8_t line)
{
    if (line < 16U) {
        s_soft_pending |= BM_BIT(line);
        const int irq = line_irq(line);
        if (irq >= 0) {
            bm_nvic_set_pending(irq);
        }
    }
}

void bm_exti_replay_active(uint32_t lines)
{
    const uint32_t imr = BM_RD(BM_EXTI->IMR);
    for (uint8_t line = 0U; line < 16U; line++) {
        const uint32_t bit = BM_BIT(line);
        if (((lines & bit) == 0U) || ((imr & bit) == 0U) || (s_port[line] == LINE_UNMAPPED)) {
            continue;
        }
        const bm_exti_edge_t edge = edges_of(line);
        const bool high = (BM_RD(BM_GPIO_REGS(s_port[line])->IDR) & bit) != 0U;
        const bool rising = ((uint32_t)edge & (uint32_t)BM_EXTI_RISING) != 0U;
        const bool falling = ((uint32_t)edge & (uint32_t)BM_EXTI_FALLING) != 0U;
        if ((rising && high) || (falling && !high)) {
            /* Not SWIER: on silicon it would set PR, but Renode raises the
             * interrupt without PR and the line then never clears. A
             * software flag and the NVIC pending bit work on both. */
            s_soft_pending |= bit;
            const int irq = line_irq(line);
            if (irq >= 0) {
                bm_nvic_set_pending(irq);
            }
        }
    }
}

void bm_exti_clear(uint8_t line)
{
    BM_WR(BM_EXTI->PR, BM_BIT(line));
    (void)BM_RD(BM_EXTI->PR);
}

bool bm_exti_pending(uint8_t line)
{
    return (BM_RD(BM_EXTI->PR) & BM_BIT(line)) != 0U;
}

void bm_exti_software_trigger(uint8_t line)
{
    BM_WR(BM_EXTI->SWIER, BM_BIT(line));
}

uint32_t bm_exti_event_count(uint8_t line)
{
    return (line < 16U) ? s_count[line] : 0U;
}

void bm_exti_dispatch(uint32_t lines_mask)
{
    const uint32_t hw = BM_RD(BM_EXTI->PR) & BM_RD(BM_EXTI->IMR) & lines_mask;
    const uint32_t soft = s_soft_pending & lines_mask;
    s_soft_pending &= ~soft;
    const uint32_t pending = hw | soft;
    for (uint8_t line = 0U; line < 16U; line++) {
        if ((pending & BM_BIT(line)) != 0U) {
            /* Clear this bit only, before the callback (BM-IRQ-06). */
            if ((hw & BM_BIT(line)) != 0U) {
                BM_WR(BM_EXTI->PR, BM_BIT(line));
            }
            s_count[line]++;
            if (s_cb[line] != 0) {
                s_cb[line](line, s_ctx[line]);
            }
        }
    }
    /* Read back so the clear reaches EXTI before exception return. */
    (void)BM_RD(BM_EXTI->PR);
    bm_dsb();
}

void EXTI0_IRQHandler(void);
void EXTI1_IRQHandler(void);
void EXTI2_IRQHandler(void);
void EXTI3_IRQHandler(void);
void EXTI4_IRQHandler(void);
void EXTI9_5_IRQHandler(void);
void EXTI15_10_IRQHandler(void);

void EXTI0_IRQHandler(void)
{
    bm_exti_dispatch(BM_BIT(0));
}

void EXTI1_IRQHandler(void)
{
    bm_exti_dispatch(BM_BIT(1));
}

void EXTI2_IRQHandler(void)
{
    bm_exti_dispatch(BM_BIT(2));
}

void EXTI3_IRQHandler(void)
{
    bm_exti_dispatch(BM_BIT(3));
}

void EXTI4_IRQHandler(void)
{
    bm_exti_dispatch(BM_BIT(4));
}

void EXTI9_5_IRQHandler(void)
{
    bm_exti_dispatch(0x03E0UL);
}

void EXTI15_10_IRQHandler(void)
{
    bm_exti_dispatch(0xFC00UL);
}
