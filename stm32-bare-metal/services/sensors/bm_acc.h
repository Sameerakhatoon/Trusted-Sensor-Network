/* SPDX-License-Identifier: Apache-2.0 */
/*
 * On-board accelerometer (section 6.12). The Discovery board carries a
 * LIS3DSH (MB997C to E, WHO_AM_I 0x3F) or a LIS302DL (MB997B, 0x3B); the
 * newest MB997G carries an IIS2DLPC (docs/hw/board-revision.md). The driver
 * reads WHO_AM_I (register 0x0F) and picks a backend; anything else is
 * reported with its raw ID and the rest of the system runs without it.
 *
 * Register addresses, bit positions and sensitivities: LIS3DSH datasheet
 * (ST DocID022405) and LIS302DL datasheet (ST DocID12726); check both against
 * the delivered part (HIL-ACC-01).
 */
#ifndef BM_ACC_H
#define BM_ACC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

#define BM_ACC_REG_WHO_AM_I   0x0FU
#define BM_ACC_READ           0x80U
#define BM_ACC_LIS302DL_MULTI 0x40U /* LIS302DL: address auto-increment bit */

/* LIS3DSH registers */
#define LIS3DSH_CTRL_REG4 0x20U /* ODR[7:4], BDU[3], ZEN, YEN, XEN */
#define LIS3DSH_CTRL_REG1 0x21U /* state machine 1 control */
#define LIS3DSH_CTRL_REG3 0x23U /* DR_EN[7], IEA[6], IEL[5], INT2_EN[4], INT1_EN[3] */
#define LIS3DSH_CTRL_REG5 0x24U /* BW[7:6], FSCALE[5:3] */
/* BOOT[7], FIFO_EN[6], WTM_EN[5], ADD_INC[4], P1_EMPTY[3], P1_WTM[2],
 * P1_OVERRUN[1], P2_BOOT[0]. WTM_EN and the P1_ bits are not stated elsewhere
 * in this repository: check against the datasheet. */
#define LIS3DSH_CTRL_REG6 0x25U
#define LIS3DSH_OUT_X_L   0x28U
/* FIFO_CTRL: FMODE[7:5] (000 bypass, 001 FIFO, 010 stream), WTMP[4:0], the
 * watermark level. FIFO_SRC (read only): WTM[7] (level at or above WTMP),
 * OVRN_FIFO[6] (a sample was overwritten), EMPTY[5], FSS[4:0] (stored
 * samples). Mode codes and bit positions: check against the datasheet. */
#define LIS3DSH_FIFO_CTRL 0x2EU
#define LIS3DSH_FIFO_SRC  0x2FU
#define LIS3DSH_ST1_1     0x40U
#define LIS3DSH_THRS1_1   0x57U
#define LIS3DSH_MASK1_B   0x59U
#define LIS3DSH_MASK1_A   0x5AU
#define LIS3DSH_SETT1     0x5BU

/* LIS302DL registers */
#define LIS302DL_CTRL_REG1   0x20U /* DR[7], PD[6], FS[5], ZEN, YEN, XEN */
#define LIS302DL_CTRL_REG3   0x22U /* I2CFG[5:3], I1CFG[2:0] */
#define LIS302DL_OUT_X       0x29U
#define LIS302DL_FF_WU_CFG_1 0x30U
#define LIS302DL_FF_WU_THS_1 0x32U
#define LIS302DL_FF_WU_DUR_1 0x33U

typedef enum { BM_ACC_NONE = 0, BM_ACC_LIS3DSH = 1, BM_ACC_LIS302DL = 2, BM_ACC_UNKNOWN = 3 } bm_acc_type_t;

/* Bus: one full-duplex transfer with chip select. The target binds it to
 * SPI1 and PE3; host tests bind it to a register-file fake. */
typedef struct {
    bm_err_t (*xfer)(const uint8_t *tx, uint8_t *rx, size_t len);
    /* Optional: start an asynchronous burst and call done(status) later. */
    bm_err_t (*xfer_async)(const uint8_t *tx, uint8_t *rx, size_t len, void (*done)(bm_err_t, void *), void *ctx);
    /* Optional, with xfer_async: run the INT1 path again from a fresh
     * interrupt (the board pends the INT1 EXTI line), so a FIFO drain that
     * needs another burst continues without nesting (BM-ACC-07). */
    void (*rerun)(void);
} bm_acc_bus_t;

typedef void (*bm_acc_cb_t)(const int16_t mg[3], void *ctx);

/* FIFO watermark callback (BM-ACC-07): n samples in milli-g, oldest first,
 * and overrun = 1 when FIFO_SRC OVRN_FIFO was set at the watermark (samples
 * were lost before these). Runs in interrupt context at BM_PRIO_SENSOR (the
 * SPI1 DMA completion); mg is valid only during the call. */
typedef void (*bm_acc_fifo_cb_t)(const int16_t (*mg)[3], uint8_t n, uint8_t overrun, void *ctx);

/* FIFO watermark range (FIFO_CTRL WTMP is 5 bits; the FIFO holds 32
 * samples) and the largest burst: the address byte plus 6 bytes a sample. */
#define BM_ACC_FIFO_WTM_MAX   31U
#define BM_ACC_FIFO_BURST_MAX (1U + (6U * BM_ACC_FIFO_WTM_MAX))

/*
 * init(odr_hz, range_g): LIS3DSH 100 or 400 Hz at +/-2 g (BM-ACC-03,
 * BM-ACC-07); LIS302DL 100 Hz at +/-2.3 g. Anything else: BM_ERR_BADARG.
 *
 * INT1 (PE0, EXTI0) carries one source at a time: data ready
 * (enable_drdy_irq) or the FIFO watermark (enable_fifo). Enabling one turns
 * the other off first (CTRL_REG3 DR_EN, CTRL_REG6 FIFO_EN and P1_WTM,
 * FIFO_CTRL back to bypass), so the callback of the old mode is not called
 * again; a burst already in flight for the old mode is dropped. While the
 * switch is in progress the driver ignores INT1. An enable can return
 * BM_ERR_BUSY when it meets an interrupt-driven burst on the bus; calling it
 * again is safe.
 *
 * enable_fifo(watermark, cb, ctx): stream mode with the watermark interrupt
 * on INT1. Each watermark interrupt reads FIFO_SRC, then starts one DMA burst
 * of watermark x 6 bytes from OUT_X_L and calls cb with n = watermark.
 * watermark 1 to BM_ACC_FIFO_WTM_MAX, else BM_ERR_BADARG. The LIS302DL has
 * no FIFO: BM_ERR_UNSUPPORTED.
 */
typedef struct {
    bm_err_t (*init)(uint16_t odr_hz, uint8_t range_g);
    bm_err_t (*read_xyz_mg)(int16_t out[3]);
    bm_err_t (*enable_drdy_irq)(bm_acc_cb_t cb, void *ctx);
    bm_err_t (*enable_motion_wake)(uint16_t threshold_mg);
    bm_err_t (*enable_fifo)(uint8_t watermark, bm_acc_fifo_cb_t cb, void *ctx);
    const char *name;
} acc_ops_t;

/* Bind the bus. Must be called before bm_acc_probe(). */
void bm_acc_set_bus(const bm_acc_bus_t *bus);
/* Read WHO_AM_I and return the backend, or NULL (BM-ACC-01). *raw_id gets
 * the value read. */
const acc_ops_t *bm_acc_probe(uint8_t *raw_id);
bm_acc_type_t bm_acc_type(void);

/* Pure conversions (UT-ACC-02): raw counts to milli-g, integer only.
 * LIS3DSH +/-2 g: 0.06 mg per digit. LIS302DL +/-2.3 g: 18 mg per digit. */
int16_t bm_acc_lis3dsh_mg(int16_t raw);
int16_t bm_acc_lis302dl_mg(int8_t raw);

/* INT1 path, called from the EXTI0 callback (exported for tests). In
 * data-ready mode it starts the 6-byte burst and the completion converts and
 * calls the user callback (BM-ACC-04). In FIFO mode it reads FIFO_SRC, skips
 * the interrupt when WTM is clear, else starts the watermark burst
 * (BM-ACC-07). With neither mode enabled it does nothing. */
void bm_acc_on_drdy(void);
/* Stall check from the time base. When no sample arrived for 50 ms in
 * data-ready mode, or for 50 ms plus one watermark period in FIFO mode, it
 * runs the INT1 path once, which reads the outputs (clearing data ready) or
 * the FIFO (bringing its level under the watermark so INT1 can rise again),
 * and counts a stall. */
void bm_acc_poll(uint32_t now_ms);

typedef struct {
    uint32_t samples;     /* samples delivered, in either mode */
    uint32_t drdy_stalls; /* INT1 stalls recovered by bm_acc_poll, either mode */
    uint32_t bus_errors;
    uint8_t who_am_i;
    uint32_t fifo_bursts;   /* watermark callbacks */
    uint32_t fifo_overruns; /* watermark callbacks with overrun = 1 */
    uint32_t fifo_skipped;  /* INT1 in FIFO mode with WTM clear: no burst */
} bm_acc_stats_t;
void bm_acc_get_stats(bm_acc_stats_t *out);

/* Target binding: SPI1 with CS on PE3, mode 3, /16 (5.25 MHz). */
bm_err_t bm_acc_board_init(void) BM_MUST_CHECK;

#endif /* BM_ACC_H */
