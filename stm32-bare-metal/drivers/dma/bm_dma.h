/* SPDX-License-Identifier: Apache-2.0 */
/*
 * DMA stream driver (section 6.8, RM0090 DMA controller chapter).
 *
 * Constraints stated here as the spec asks:
 *  - DMA2 is used only for APB2 peripherals (SPI1, ADC1) and memory to memory
 *    tests, never for GPIO or other AHB peripherals, because of the DMA2
 *    AHB/APB2 concurrency erratum (ES0182 DMA section, AN4031).
 *  - Memory buffers must be in SRAM1 or SRAM2 (.dma_bss); CCM is not on the
 *    DMA bus (ADR-004). Flash is allowed as a memory-to-peripheral source.
 *  - Only DMA2 can do memory to memory.
 *  - The F4 has no data cache in front of SRAM, so no cache maintenance.
 */
#ifndef BM_DMA_H
#define BM_DMA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

typedef enum { BM_DMA_P2M = 0, BM_DMA_M2P = 1, BM_DMA_M2M = 2 } bm_dma_dir_t;
typedef enum { BM_DMA_EV_HALF = 0, BM_DMA_EV_DONE = 1, BM_DMA_EV_ERROR = 2 } bm_dma_event_t;

typedef void (*bm_dma_cb_t)(bm_dma_event_t ev, void *ctx);

typedef struct {
    uint8_t ctrl;    /* 1 or 2 */
    uint8_t stream;  /* 0 to 7 */
    uint8_t channel; /* 0 to 7 */
    bm_dma_dir_t dir;
    bool circular;
    bool minc;
    bool pinc;
    uint8_t psize;    /* 1, 2 or 4 bytes */
    uint8_t msize;    /* 1, 2 or 4 bytes */
    uint8_t priority; /* PL 0 to 3 */
    bool half_irq;    /* HTIE, needed for circular reception */
} bm_dma_cfg_t;

/* Stream and channel assignments, from the RM0090 DMA1 and DMA2 request
 * mapping tables (BM-DMA-05). One table; a host test checks no stream is
 * assigned twice. */
typedef enum {
    BM_DMA_REQ_USART2_RX = 0, /* DMA1 stream 5 channel 4, circular */
    BM_DMA_REQ_USART2_TX,     /* DMA1 stream 6 channel 4 */
    BM_DMA_REQ_SPI1_RX,       /* DMA2 stream 2 channel 3 */
    BM_DMA_REQ_SPI1_TX,       /* DMA2 stream 3 channel 3 */
    BM_DMA_REQ_ADC1,          /* DMA2 stream 4 channel 0, circular */
    BM_DMA_REQ_MEM2MEM,       /* DMA2 stream 1, tests only */
    BM_DMA_REQ_COUNT
} bm_dma_req_t;

typedef struct {
    const char *name;
    uint8_t ctrl;
    uint8_t stream;
    uint8_t channel;
} bm_dma_assign_t;

extern const bm_dma_assign_t g_bm_dma_assign[BM_DMA_REQ_COUNT];
/* Returns -1 if every stream is used once, else the index of a duplicate. */
int bm_dma_check_assignments(const bm_dma_assign_t *table, size_t n);

/* Pure address check (BM-DMA-04): memory must be SRAM1 or SRAM2; flash is
 * accepted only as the source of a memory-to-peripheral or memory-to-memory
 * transfer; the peripheral side must be in peripheral space. */
bm_err_t bm_dma_check_addr(bm_dma_dir_t dir, uintptr_t periph, uintptr_t mem);

/* Configure a stream (BM-DMA-01): disable, wait EN = 0, clear the five flags,
 * then PAR, M0AR, NDTR, FCR, CR. The CR value is read back and BM_ERR_HW is
 * returned if CIRC or HTIE did not stick (BM-DMA-03). For BM_DMA_M2M, periph
 * is the source address. The stream is left disabled. */
bm_err_t bm_dma_config(const bm_dma_cfg_t *c, volatile void *periph, void *mem, uint16_t count, bm_dma_cb_t cb,
                       void *ctx) BM_MUST_CHECK;
bm_err_t bm_dma_start(uint8_t ctrl, uint8_t stream) BM_MUST_CHECK;
bm_err_t bm_dma_stop(uint8_t ctrl, uint8_t stream);
/* Restart a configured, disabled (or completed) stream with a new memory
 * address and count, keeping its CR settings. Used for the UART TX chunks and
 * the re-armed RX fallback. */
bm_err_t bm_dma_rearm(uint8_t ctrl, uint8_t stream, void *mem, uint16_t count) BM_MUST_CHECK;
uint16_t bm_dma_remaining(uint8_t ctrl, uint8_t stream);
bool bm_dma_busy(uint8_t ctrl, uint8_t stream);
/* Enable the stream's NVIC vector at a level from irq_prio.h. */
bm_err_t bm_dma_irq_enable(uint8_t ctrl, uint8_t stream, uint8_t level) BM_MUST_CHECK;

/* Stream interrupt body: reads and clears the flags, then calls back. */
void bm_dma_irq(uint8_t ctrl, uint8_t stream);

typedef struct {
    uint32_t transfer_errors;
    uint32_t fifo_errors;
    uint32_t direct_errors;
} bm_dma_stream_stats_t;
void bm_dma_get_stats(uint8_t ctrl, uint8_t stream, bm_dma_stream_stats_t *out);

/* Test hook, absent from release builds (FI-DMA-01, HIL-DMA-01): replace the
 * peripheral address of a configured, disabled stream without the
 * bm_dma_check_addr() test, so a transfer from a reserved address can
 * provoke a transfer error. BM_ERR_BUSY while the stream is enabled. */
#if !defined(BM_RELEASE) || !BM_RELEASE
bm_err_t bm_dma_test_set_par(uint8_t ctrl, uint8_t stream, uint32_t addr) BM_MUST_CHECK;
#endif

/* Flag bit offset of a stream inside LISR/HISR (0, 6, 16, 22). */
static inline uint32_t bm_dma_flag_shift(uint8_t stream)
{
    static const uint8_t shift[4] = {0U, 6U, 16U, 22U};
    return shift[stream & 3U];
}

#endif /* BM_DMA_H */
