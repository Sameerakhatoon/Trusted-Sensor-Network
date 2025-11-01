/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BM_PERIPH_CMDS_H
#define BM_PERIPH_CMDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_proto.h"
#include "bme280.h"

/* TEST_RUN ids served by periph_cmds.c (mirrored in bmtool.protocol.TR). */
enum {
    BM_TR_CAN_SELFTEST = 11,
    BM_TR_I2C_PROBE = 12,
    BM_TR_SPI_WHOAMI = 13,
    BM_TR_ACC_SAMPLE = 14,
    BM_TR_BME_MEASURE = 15,
    BM_TR_RTC = 18,
    BM_TR_MPU_REGIONS_EXT = 19,
    BM_TR_IWDG = 21,
    BM_TR_WWDG = 22,
    BM_TR_CAN_SEND_MANY = 25,
    BM_TR_LSI = 28,
    BM_TR_CAN_RX_HOOK = 67, /* RX hook calls, last and largest pending */
    BM_TR_ACC_FIFO = 68,    /* 400 Hz FIFO watermark run, then data ready again */
};

extern const bm_proto_cmd_t g_bm_periph_cmds[];
extern const uint32_t g_bm_periph_cmd_count;

void bm_periph_init(void);
void bm_periph_poll(void);
bm_err_t bm_periph_test_run(uint8_t id, const uint8_t *b, size_t len, uint8_t *r, size_t *rl);
/* The BME280 set up at boot, or NULL when its initialisation failed. */
const bme280_t *bm_periph_bme(void);
/* Stop (or resume) the main loop's supervision check-in, so the IWDG is no
 * longer refreshed (FI-WDG-01, HIL-WDG-01). */
void bm_periph_block_checkin(bool block);

#endif /* BM_PERIPH_CMDS_H */
