/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Bench TEST_RUN commands for the HIL suite (tests/hil/README.md). Test
 * builds only (ADR-012): bench_cmds.c is not compiled into release images.
 */
#ifndef BM_BENCH_CMDS_H
#define BM_BENCH_CMDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bm_err.h"

/* TEST_RUN ids served by bench_cmds.c (mirrored in bmtool.protocol.TR).
 * Ids 16, 17, 23 and 24 stay unused: older bmtool versions named them. */
enum {
    BM_TR_BOOT_TRACE = 29,         /* TP0 high at the start of main() on the next boots */
    BM_TR_MCO1 = 30,               /* PA8 = HSE / 5 */
    BM_TR_GPIO_TOGGLE_STRESS = 31, /* BSRR toggles of TP0 from main and TP1 from an ISR */
    BM_TR_GPIO_LOCK_PROBE = 32,    /* PE10 MODER before and after a write under LCKR */
    BM_TR_GPIO_RECONFIG_LEDS = 33, /* PD12 to PD15 input to output with a preset level */
    BM_TR_EXTI_LOOP_COUNT = 34,    /* TIM4 CH1 looped to PB4 on EXTI 4: callbacks and periods */
    BM_TR_IRQ_LATENCY = 35,        /* EXTI 4 entry latency, idle, BASEPRI or PRIMASK main */
    BM_TR_TIME_PULSE = 36,         /* TP1 rises every period of the time base */
    BM_TR_DELAY_PULSE = 37,        /* TP1 high around bm_delay_us() */
    BM_TR_DMA_M2M_64K = 38,        /* 64 KB flash to SRAM1 by DMA2, CPU CRC in parallel */
    BM_TR_DMA_TEIF = 39,           /* DMA2 stream 1 from a reserved address: TEIF */
    BM_TR_UART_SET_BAUD = 40,      /* USART2 baud rate, after the reply */
    BM_TR_UART_ECHO = 41,          /* raw echo of n bytes, then the framed protocol again */
    BM_TR_UART_RX_LATENCY = 42,    /* RX deliveries by source and worst byte age */
    BM_TR_LOG_RING_TEAR = 43,      /* torn record at the backup SRAM log ring head */
    BM_TR_LOG_TEXT_VS_TOKEN = 44,  /* wire bytes of tokenized against text logging */
    BM_TR_LOG_SWO = 45,            /* log records also on ITM port 1 */
    BM_TR_I2C_SPEED = 46,          /* I2C1 at 400 kHz or 88 kHz */
    BM_TR_I2C_SOAK = 47,           /* n back-to-back BME280 burst reads */
    BM_TR_BME_STREAM = 48,         /* continuous BME280 burst reads from the main loop */
    BM_TR_BME_CYCLES = 49,         /* DWT cycles of the three compensation functions */
    BM_TR_CAN_BITRATE = 50,        /* CAN1 re-initialised at a bit rate */
    BM_TR_CAN_ESR = 51,            /* CAN1 ESR */
    BM_TR_CAN_REINIT = 52,         /* bm_can_init() with or without the PD0 pull-up */
    BM_TR_IC_STATUS = 53,          /* last input-capture result and overcaptures */
    BM_TR_CRC_BUSY = 54,           /* CRC unit used from main and from a timer ISR */
    BM_TR_FLASH_INJECT = 55,       /* PGSERR, PGAERR or PGPERR on sector 11 */
    BM_TR_IWDG_TIMEOUT_TRACE = 56, /* IWDG with TP2 pulses at 5 refreshes, then none */
    BM_TR_IWDG_RELOAD_STOP = 57,   /* new IWDG reload, then Stop, n times */
    BM_TR_SUP_BREADCRUMB = 58,     /* supervision breadcrumb kept across the reset */
    BM_TR_RTC_LOCK_CHECK = 59,     /* RTC_TR against a write without the WPR key */
    BM_TR_RTC_CONFIG = 60,         /* RTC from LSE or LSI, calibrated or nominal */
    BM_TR_BKPSRAM_PATTERN = 61,    /* backup SRAM test pattern and BRE */
    BM_TR_PWR_AUDIT = 62,          /* MODER of every port, clock enables, DBGMCU_CR */
    BM_TR_RUN_HOLD = 63,           /* busy loop for n seconds */
    BM_TR_SLEEP_HOLD = 64,         /* Sleep for n seconds, woken by the 1 ms tick */
    BM_TR_STOP_HOLD = 65,          /* Stop with LPDS and FPDS choices, optional trace */
    BM_TR_FPU_LATENCY = 66,        /* interrupt entry in the three FPU context cases */
};

/* True when id is a bench command. */
bool bm_bench_serves(uint8_t id);
/* TEST_RUN body b (b[0] is the id), reply into r. A command not served here
 * is BM_ERR_UNSUPPORTED; an argument length other than the command's is
 * BM_ERR_BADARG with an empty reply. */
bm_err_t bm_bench_test_run(uint8_t id, const uint8_t *b, size_t len, uint8_t *r, size_t *rl);
/* The documented argument and reply lengths of a command, for host tests;
 * false when id is not a bench command. */
bool bm_bench_lengths(uint8_t id, size_t *args, size_t *reply);

/* First statement of main(): TP0 high when boot_trace armed it. */
void bm_bench_boot_trace(void);
void bm_bench_init(void);
/* Main loop: work that must follow the reply (baud change, BME280 stream). */
void bm_bench_poll(void);

#endif /* BM_BENCH_CMDS_H */
