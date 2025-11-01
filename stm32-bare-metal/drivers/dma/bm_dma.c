/* SPDX-License-Identifier: Apache-2.0 */
#include "bm_dma.h"

#include <stddef.h>

#include "bm_cpu.h"
#include "bm_irq.h"
#include "bm_nvic.h"
#include "bm_regs.h"
#include "bm_sys.h"

#define DMA_EN_TIMEOUT_US 100U

const bm_dma_assign_t g_bm_dma_assign[BM_DMA_REQ_COUNT] = {
    [BM_DMA_REQ_USART2_RX] = {"USART2_RX", 1U, 5U, 4U}, [BM_DMA_REQ_USART2_TX] = {"USART2_TX", 1U, 6U, 4U},
    [BM_DMA_REQ_SPI1_RX] = {"SPI1_RX", 2U, 2U, 3U},     [BM_DMA_REQ_SPI1_TX] = {"SPI1_TX", 2U, 3U, 3U},
    [BM_DMA_REQ_ADC1] = {"ADC1", 2U, 4U, 0U},           [BM_DMA_REQ_MEM2MEM] = {"MEM2MEM", 2U, 1U, 0U},
};

typedef struct {
    bm_dma_cb_t cb;
    void *ctx;
    bm_dma_stream_stats_t stats;
} stream_state_t;

static stream_state_t s_state[2][8];

int bm_dma_check_assignments(const bm_dma_assign_t *table, size_t n)
{
    for (size_t i = 0U; i < n; i++) {
        if ((table[i].ctrl < 1U) || (table[i].ctrl > 2U) || (table[i].stream > 7U) || (table[i].channel > 7U)) {
            return (int)i;
        }
        for (size_t j = i + 1U; j < n; j++) {
            if ((table[i].ctrl == table[j].ctrl) && (table[i].stream == table[j].stream)) {
                return (int)j;
            }
        }
    }
    return -1;
}

static bool in_sram(uintptr_t a)
{
    return (a >= BM_SRAM1_BASE_ADDR) && (a < (BM_SRAM2_BASE_ADDR + BM_SRAM2_SIZE));
}

static bool in_flash(uintptr_t a)
{
    return (a >= BM_FLASH_BASE_ADDR) && (a < (BM_FLASH_BASE_ADDR + BM_FLASH_SIZE));
}

static bool in_periph(uintptr_t a)
{
    return (a >= 0x40000000UL) && (a < 0x60000000UL);
}

bm_err_t bm_dma_check_addr(bm_dma_dir_t dir, uintptr_t periph, uintptr_t mem)
{
#if defined(BM_HOST) && BM_HOST
    /* Host test seam: pointers above 4 GB are host buffers, accepted so the
     * drivers' logic can run against fakes. 32-bit addresses are checked
     * exactly as on the target (UT-DMA-03). */
    if ((uint64_t)mem > 0xFFFFFFFFULL) {
        return BM_OK;
    }
#endif
    switch (dir) {
    case BM_DMA_P2M:
        return (in_periph(periph) && in_sram(mem)) ? BM_OK : BM_ERR_BADADDR;
    case BM_DMA_M2P:
        return (in_periph(periph) && (in_sram(mem) || in_flash(mem))) ? BM_OK : BM_ERR_BADADDR;
    case BM_DMA_M2M:
        /* periph is the source; mem is the destination. */
        return ((in_sram(periph) || in_flash(periph)) && in_sram(mem)) ? BM_OK : BM_ERR_BADADDR;
    default:
        return BM_ERR_BADARG;
    }
}

static uint32_t size_code(uint8_t bytes)
{
    return (bytes == 4U) ? 2U : ((bytes == 2U) ? 1U : 0U);
}

static void clear_flags(bm_dma_regs_t *d, uint8_t stream, uint32_t flags)
{
    const uint32_t v = flags << bm_dma_flag_shift(stream);
    if (stream < 4U) {
        BM_WR(d->LIFCR, v);
    } else {
        BM_WR(d->HIFCR, v);
    }
}

static uint32_t read_flags(bm_dma_regs_t *d, uint8_t stream)
{
    const uint32_t isr = (stream < 4U) ? BM_RD(d->LISR) : BM_RD(d->HISR);
    return (isr >> bm_dma_flag_shift(stream)) & BM_DMA_FLAG_ALL;
}

bm_err_t bm_dma_config(const bm_dma_cfg_t *c, volatile void *periph, void *mem, uint16_t count, bm_dma_cb_t cb,
                       void *ctx)
{
    if ((c == 0) || (c->ctrl < 1U) || (c->ctrl > 2U) || (c->stream > 7U) || (c->channel > 7U) || (c->priority > 3U) ||
        (count == 0U)) {
        return BM_ERR_BADARG;
    }
    if ((c->dir == BM_DMA_M2M) && ((c->ctrl != 2U) || c->circular)) {
        return BM_ERR_BADARG; /* only DMA2 does memory to memory, never circular */
    }
    const bm_err_t aerr = bm_dma_check_addr(c->dir, (uintptr_t)periph, (uintptr_t)mem);
    if (aerr != BM_OK) {
        return aerr;
    }

    bm_rcc_enable(&BM_RCC->AHB1ENR, (c->ctrl == 1U) ? BM_RCC_AHB1ENR_DMA1EN : BM_RCC_AHB1ENR_DMA2EN);
    bm_dma_regs_t *d = BM_DMA_REGS(c->ctrl);
    bm_dma_stream_regs_t *s = &d->STREAM[c->stream];

    /* 1. Disable and wait for EN to read 0: re-enabling before it clears
     *    fails silently (RM0090 stream configuration procedure). */
    BM_CLR(s->CR, BM_DMA_SCR_EN);
    if (bm_wait_reg(&s->CR, BM_DMA_SCR_EN, 0U, DMA_EN_TIMEOUT_US) != BM_OK) {
        return BM_ERR_TIMEOUT;
    }
    /* 2. Clear all five stream flags. */
    clear_flags(d, c->stream, BM_DMA_FLAG_ALL);
    /* 3 to 6. Addresses, count, FIFO (direct mode, FIFO error interrupt). */
    BM_WR(s->PAR, (uint32_t)(uintptr_t)periph);
    BM_WR(s->M0AR, (uint32_t)(uintptr_t)mem);
    BM_WR(s->NDTR, count);
    BM_WR(s->FCR, BM_DMA_SFCR_FEIE);
    /* 7. Control register, stream still disabled. */
    uint32_t cr = BM_FIELD(c->channel, BM_DMA_SCR_CHSEL_Pos) | BM_FIELD(c->priority, BM_DMA_SCR_PL_Pos) |
                  BM_FIELD(size_code(c->msize), BM_DMA_SCR_MSIZE_Pos) |
                  BM_FIELD(size_code(c->psize), BM_DMA_SCR_PSIZE_Pos) | BM_FIELD((uint32_t)c->dir, BM_DMA_SCR_DIR_Pos) |
                  BM_DMA_SCR_TCIE | BM_DMA_SCR_TEIE | BM_DMA_SCR_DMEIE;
    if (c->minc) {
        cr |= BM_DMA_SCR_MINC;
    }
    if (c->pinc) {
        cr |= BM_DMA_SCR_PINC;
    }
    if (c->circular) {
        cr |= BM_DMA_SCR_CIRC;
    }
    if (c->half_irq) {
        cr |= BM_DMA_SCR_HTIE;
    }
    BM_WR(s->CR, cr);

    s_state[c->ctrl - 1U][c->stream].cb = cb;
    s_state[c->ctrl - 1U][c->stream].ctx = ctx;

    /* BM-DMA-03: a model or silicon that drops mode bits is detected here
     * rather than mishandled later (Renode 1.17 drops CIRC and HTIE). */
    const uint32_t mode_bits = BM_DMA_SCR_CIRC | BM_DMA_SCR_HTIE;
    if ((BM_RD(s->CR) & mode_bits) != (cr & mode_bits)) {
        return BM_ERR_HW;
    }
    return BM_OK;
}

bm_err_t bm_dma_start(uint8_t ctrl, uint8_t stream)
{
    if ((ctrl < 1U) || (ctrl > 2U) || (stream > 7U)) {
        return BM_ERR_BADARG;
    }
    bm_dma_regs_t *d = BM_DMA_REGS(ctrl);
    clear_flags(d, stream, BM_DMA_FLAG_ALL);
    BM_SET(d->STREAM[stream].CR, BM_DMA_SCR_EN);
    return BM_OK;
}

bm_err_t bm_dma_stop(uint8_t ctrl, uint8_t stream)
{
    if ((ctrl < 1U) || (ctrl > 2U) || (stream > 7U)) {
        return BM_ERR_BADARG;
    }
    bm_dma_regs_t *d = BM_DMA_REGS(ctrl);
    BM_CLR(d->STREAM[stream].CR, BM_DMA_SCR_EN);
    const bm_err_t err = bm_wait_reg(&d->STREAM[stream].CR, BM_DMA_SCR_EN, 0U, DMA_EN_TIMEOUT_US);
    clear_flags(d, stream, BM_DMA_FLAG_ALL);
    return err;
}

bm_err_t bm_dma_rearm(uint8_t ctrl, uint8_t stream, void *mem, uint16_t count)
{
    if ((ctrl < 1U) || (ctrl > 2U) || (stream > 7U) || (count == 0U)) {
        return BM_ERR_BADARG;
    }
    bm_dma_stream_regs_t *s = &BM_DMA_REGS(ctrl)->STREAM[stream];
    if ((BM_RD(s->CR) & BM_DMA_SCR_EN) != 0U) {
        BM_CLR(s->CR, BM_DMA_SCR_EN);
        if (bm_wait_reg(&s->CR, BM_DMA_SCR_EN, 0U, DMA_EN_TIMEOUT_US) != BM_OK) {
            return BM_ERR_TIMEOUT;
        }
    }
    if (mem != NULL) {
        BM_WR(s->M0AR, (uint32_t)(uintptr_t)mem);
    }
    BM_WR(s->NDTR, count);
    clear_flags(BM_DMA_REGS(ctrl), stream, BM_DMA_FLAG_ALL);
    BM_SET(s->CR, BM_DMA_SCR_EN);
    return BM_OK;
}

uint16_t bm_dma_remaining(uint8_t ctrl, uint8_t stream)
{
    return (uint16_t)BM_RD(BM_DMA_REGS(ctrl)->STREAM[stream & 7U].NDTR);
}

bool bm_dma_busy(uint8_t ctrl, uint8_t stream)
{
    return (BM_RD(BM_DMA_REGS(ctrl)->STREAM[stream & 7U].CR) & BM_DMA_SCR_EN) != 0U;
}

static int stream_irq(uint8_t ctrl, uint8_t stream)
{
    static const uint8_t dma1[8] = {11U, 12U, 13U, 14U, 15U, 16U, 17U, 47U};
    static const uint8_t dma2[8] = {56U, 57U, 58U, 59U, 60U, 68U, 69U, 70U};
    return (int)((ctrl == 1U) ? dma1[stream & 7U] : dma2[stream & 7U]);
}

bm_err_t bm_dma_irq_enable(uint8_t ctrl, uint8_t stream, uint8_t level)
{
    if ((ctrl < 1U) || (ctrl > 2U) || (stream > 7U)) {
        return BM_ERR_BADARG;
    }
    return bm_nvic_enable(stream_irq(ctrl, stream), level);
}

void bm_dma_irq(uint8_t ctrl, uint8_t stream)
{
    bm_dma_regs_t *d = BM_DMA_REGS(ctrl);
    stream_state_t *st = &s_state[ctrl - 1U][stream & 7U];
    const uint32_t f = read_flags(d, stream);
    clear_flags(d, stream, f);

    if ((f & (BM_DMA_FLAG_TEIF | BM_DMA_FLAG_FEIF | BM_DMA_FLAG_DMEIF)) != 0U) {
        if ((f & BM_DMA_FLAG_TEIF) != 0U) {
            st->stats.transfer_errors++;
        }
        if ((f & BM_DMA_FLAG_FEIF) != 0U) {
            st->stats.fifo_errors++;
        }
        if ((f & BM_DMA_FLAG_DMEIF) != 0U) {
            st->stats.direct_errors++;
        }
        /* A FIFO error alone in direct mode does not stop the stream; a
         * transfer error disables it in hardware. Both are reported. */
        if (st->cb != 0) {
            st->cb(BM_DMA_EV_ERROR, st->ctx);
        }
    }
    if (((f & BM_DMA_FLAG_HTIF) != 0U) && (st->cb != 0)) {
        st->cb(BM_DMA_EV_HALF, st->ctx);
    }
    if (((f & BM_DMA_FLAG_TCIF) != 0U) && (st->cb != 0)) {
        st->cb(BM_DMA_EV_DONE, st->ctx);
    }
    bm_dsb();
}

void bm_dma_get_stats(uint8_t ctrl, uint8_t stream, bm_dma_stream_stats_t *out)
{
    if ((out != 0) && (ctrl >= 1U) && (ctrl <= 2U) && (stream <= 7U)) {
        *out = s_state[ctrl - 1U][stream].stats;
    }
}

#if !defined(BM_RELEASE) || !BM_RELEASE
bm_err_t bm_dma_test_set_par(uint8_t ctrl, uint8_t stream, uint32_t addr)
{
    if ((ctrl < 1U) || (ctrl > 2U) || (stream > 7U)) {
        return BM_ERR_BADARG;
    }
    bm_dma_stream_regs_t *s = &BM_DMA_REGS(ctrl)->STREAM[stream];
    if ((BM_RD(s->CR) & BM_DMA_SCR_EN) != 0U) {
        return BM_ERR_BUSY; /* PAR is read-only while EN is set */
    }
    BM_WR(s->PAR, addr);
    return BM_OK;
}
#endif

/* Vectors for the streams this repo uses. */
void DMA1_Stream5_IRQHandler(void);
void DMA1_Stream6_IRQHandler(void);
void DMA2_Stream1_IRQHandler(void);
void DMA2_Stream2_IRQHandler(void);
void DMA2_Stream3_IRQHandler(void);
void DMA2_Stream4_IRQHandler(void);

void DMA1_Stream5_IRQHandler(void)
{
    bm_dma_irq(1U, 5U);
}

void DMA1_Stream6_IRQHandler(void)
{
    bm_dma_irq(1U, 6U);
}

void DMA2_Stream1_IRQHandler(void)
{
    bm_dma_irq(2U, 1U);
}

void DMA2_Stream2_IRQHandler(void)
{
    bm_dma_irq(2U, 2U);
}

void DMA2_Stream3_IRQHandler(void)
{
    bm_dma_irq(2U, 3U);
}

void DMA2_Stream4_IRQHandler(void)
{
    bm_dma_irq(2U, 4U);
}
