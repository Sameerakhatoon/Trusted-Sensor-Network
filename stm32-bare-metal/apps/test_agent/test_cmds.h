/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BM_TEST_CMDS_H
#define BM_TEST_CMDS_H

#include <stdint.h>

#include "bm_proto.h"

extern const bm_proto_cmd_t g_bm_test_cmds[];
extern const uint32_t g_bm_test_cmd_count;

/* TEST_RUN identifiers (protocol type 0x21), mirrored in bmtool. */
enum {
    BM_TR_DMA_M2M = 1,      /* DMA2 stream 1 memory to memory, 4 KB */
    BM_TR_CRC_HW = 2,       /* hardware CRC check value */
    BM_TR_DMA_CIRC = 3,     /* CIRC/HTIE read-back (BM-DMA-03) */
    BM_TR_DELAY_US = 4,     /* bm_delay_us against the cycle counter */
    BM_TR_DMA_BADADDR = 5,  /* CCM buffer refused */
    BM_TR_TIME = 6,         /* SysTick milliseconds and microseconds */
    BM_TR_GPIO_LOCK = 7,    /* LCKR sequence on a spare pin */
    BM_TR_LOG_FLOOD = 8,    /* log from an ISR under load: drops, never blocks */
    BM_TR_EXTI_SW = 9,      /* EXTI software trigger reaches the callback */
    BM_TR_LOG_REPLAY = 10,  /* count backup SRAM ring records */
    BM_TR_BUTTON = 26,      /* debounced button: pressed state and press count */
    BM_TR_MPU_REGIONS = 20, /* RBAR and RASR of regions 0 to 7 */
    BM_TR_UART_BURST = 27,  /* send n bytes as BURST frames through the TX ring */
};

void bm_test_agent_init(void);
void bm_test_agent_poll(void);
/* Map EXTI line 4 back to PE4, the software-triggered test line (exti_sw,
 * log_flood), after a bench command borrowed it for PB4. */
bm_err_t bm_test_agent_exti_restore(void) BM_MUST_CHECK;

#endif /* BM_TEST_CMDS_H */
