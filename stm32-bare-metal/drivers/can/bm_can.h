/* SPDX-License-Identifier: Apache-2.0 */
/*
 * bxCAN driver for CAN1, classic CAN 2.0B (section 6.15, RM0090 bxCAN).
 *
 * 500 kbit/s from the 42 MHz APB1 clock: BRP 6, 1 + 11 + 2 = 14 time quanta,
 * sample point 85.7 percent, BTR 0x001A0005. 87.5 percent needs a quantum
 * count that is a multiple of 8, which 84 APB1 clocks per bit cannot give
 * with legal segment sizes; the gateway uses 87.5 percent and the shared
 * contract accepts the difference.
 *
 * MCR: TXFP = 1 (chronological transmit order, so ISO-TP frames that share
 * an identifier cannot be reordered, ADR-008), NART = 0, RFLM = 1 (a full
 * FIFO keeps the three oldest frames and counts FOVR), TTCM = 0 (time
 * triggered mode is not supported, ES0182 2.13.1), ABOM from the bus-off
 * policy (default 0: software back-off from 100 ms doubling to 3.2 s).
 *
 * Interrupts: CAN1_TX (level 9), CAN1_RX0 and RX1 (level 6), CAN1_SCE
 * (level 4: sets flags only, never calls the RTOS).
 */
#ifndef BM_CAN_H
#define BM_CAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_CAN_TXQ_LEN     32U
#define BM_CAN_RXQ_LEN     64U
#define BM_CAN_MAX_FILTERS 14U

typedef struct {
    uint32_t id;
    bool ide;
    bool rtr;
    uint8_t dlc;
    uint8_t data[8];
} bm_can_frame_t;

typedef struct {
    uint32_t id, mask;
    bool ide;
    uint8_t fifo; /* 0 or 1 */
} bm_can_filter_t;

typedef enum { BM_CAN_ERR_ACTIVE = 0, BM_CAN_ERR_WARNING, BM_CAN_ERR_PASSIVE, BM_CAN_BUS_OFF } bm_can_state_t;

typedef enum {
    BM_CAN_MODE_NORMAL = 0,
    BM_CAN_MODE_LOOPBACK,
    BM_CAN_MODE_SILENT,
    BM_CAN_MODE_SILENT_LOOPBACK
} bm_can_mode_t;

typedef struct {
    uint16_t brp;
    uint8_t bs1, bs2, sjw;
    uint16_t sp_permille;
    uint32_t btr;
} bm_can_timing_t;

typedef struct {
    uint32_t tx_frames;
    uint32_t rx_fifo[2];
    uint32_t tx_errors;
    uint32_t arb_lost;
    uint32_t fifo_overruns;
    uint32_t fifo_full;
    uint32_t rx_dropped;
    uint32_t tx_queue_full;
    uint32_t to_warning, to_passive, to_bus_off;
    uint32_t recoveries;
    uint8_t tec, rec, lec;
    uint8_t state;
} bm_can_stats_t;

/* Pure (UT-CAN-01): choose BRP, BS1 and BS2 within the bxCAN limits (BS1 1 to
 * 16, BS2 1 to 8, 8 to 25 quanta per bit) closest to the target sample point;
 * ties go to more quanta. */
bm_err_t bm_can_timing(uint32_t clk_hz, uint32_t bitrate, uint16_t sp_permille, bm_can_timing_t *out);
/* Pure (UT-CAN-04): error state from an ESR value. */
bm_can_state_t bm_can_state_from_esr(uint32_t esr);
/* Pure: back-off after the n-th bus-off, 100 ms doubling to 3.2 s. */
uint32_t bm_can_backoff_ms(uint32_t n);
/* Pure: 32-bit mask-mode filter register pair for a filter. */
void bm_can_filter_regs(const bm_can_filter_t *f, uint32_t *fr1, uint32_t *fr2);

bm_err_t bm_can_init(uint32_t bitrate, bm_can_mode_t mode, const bm_can_filter_t *filters,
                     size_t n_filters) BM_MUST_CHECK;
/* Select hardware recovery from bus-off (ABOM = 1) instead of software
 * back-off; call before bm_can_init(). */
void bm_can_set_auto_bus_off(bool abom);
bm_err_t bm_can_send(const bm_can_frame_t *f) BM_MUST_CHECK; /* queued, never blocks */

/* Received frames: *fmi is the hardware filter match index from RDTR (RM0090
 * bxCAN "Filter match index"). bm_can_init() puts filters[i] in bank i, one
 * 32-bit mask filter per bank, and bxCAN numbers filters separately for each
 * FIFO, in bank order. So fmi is the position of the matching filter among
 * the filters passed with the same .fifo, counted from 0 in the order they
 * were passed: equal to the index in the filters array only when every
 * filter targets the same FIFO. bm_can_receive_ex() also returns the FIFO,
 * and bm_can_filter_index() maps (fifo, fmi) back to the array index. */
bool bm_can_receive(bm_can_frame_t *f, uint8_t *fmi);
bool bm_can_receive_ex(bm_can_frame_t *f, uint8_t *fmi, uint8_t *fifo);
/* Index into the filters passed to bm_can_init() for a (fifo, fmi) pair, or
 * -1 when no such filter was configured. */
int bm_can_filter_index(uint8_t fifo, uint8_t fmi);

/* RX hook for an RTOS (repo 3). bm_can_rx_isr() calls it once per entry of
 * the CAN1 RX0 or RX1 interrupt, in interrupt context, after every frame of
 * that entry has been copied into the software ring and the ring head has
 * been published (data memory barrier before the head store). fifo is 0 or
 * 1; pending is the number of frames in the ring after this entry, or
 * BM_CAN_RXQ_LEN when the ring was full and frames were dropped during this
 * entry (rx_dropped went up). A hardware FIFO overrun (FOVR) only counts
 * fifo_overruns. Never called from bm_can_receive() or with interrupts
 * globally disabled. Register it before bm_can_init(); NULL disables it.
 * With no hook set the driver behaves as before.
 *
 * Priority: CAN1 RX0 and RX1 run at BM_PRIO_CAN1_RX, level 6 (irq_prio.h).
 * A hook that calls FreeRTOS FromISR APIs needs its interrupt at level 5
 * or numerically higher, so that it is masked by BASEPRI 0x50
 * (configMAX_SYSCALL_INTERRUPT_PRIORITY = 5 << 4); level 6 qualifies. */
typedef void (*bm_can_rx_hook_t)(uint8_t fifo, uint32_t pending, void *ctx);
void bm_can_set_rx_hook(bm_can_rx_hook_t hook, void *ctx);
bm_can_state_t bm_can_state(void);
void bm_can_get_stats(bm_can_stats_t *out);
/* 1 ms tick: bus-off back-off and recovery. */
void bm_can_tick(uint32_t now_ms);
uint32_t bm_can_tx_pending(void);

/* Interrupt bodies, exported for host tests. */
void bm_can_tx_isr(void);
void bm_can_rx_isr(uint8_t fifo);
void bm_can_sce_isr(void);

#endif /* BM_CAN_H */
