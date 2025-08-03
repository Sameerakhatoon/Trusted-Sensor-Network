/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The interrupt priority table (section 6.6, BM-IRQ-02, BM-IRQ-03).
 *
 * Four priority bits, all preemption (no sub-priority). Level 0 is the most
 * urgent. Levels 0 to 4 never call RTOS functions; levels 5 to 14 may call
 * FreeRTOS FromISR APIs; level 15 is PendSV and SysTick. Repo 3 sets
 * configPRIO_BITS = 4 and configMAX_SYSCALL_INTERRUPT_PRIORITY = (5 << 4).
 *
 * Every bm_nvic_enable() call in this repo passes one of these names, and the
 * host check tests/host/check_irq_table.py fails if a source is enabled
 * without an entry here (UT-IRQ-01).
 */
#ifndef BM_IRQ_PRIO_H
#define BM_IRQ_PRIO_H

#define BM_PRIO_BITS 4U
#define BM_PRIO_RTOS_MIN 5U /* first level allowed to call RTOS FromISR APIs */
#define BM_PRIO_LOWEST 15U

#define BM_PRIO_FAULTS 0U        /* MemManage, BusFault, UsageFault */
#define BM_PRIO_TIM3_IC 1U       /* input capture timestamps */
#define BM_PRIO_WWDG 2U          /* early wake-up before the window closes */
/* level 3 kept free for a future hard real-time source */
#define BM_PRIO_CAN1_SCE 4U      /* bus-off must stop TX quickly; sets a flag */
#define BM_PRIO_I2C1 5U          /* 1 and 2 byte read timing (ADR-007) */
#define BM_PRIO_CAN1_RX 6U       /* hardware FIFO holds only 3 frames */
#define BM_PRIO_UART_RX 7U       /* DMA1 stream 5 and USART2 IDLE */
#define BM_PRIO_SENSOR 8U        /* DMA2 streams 2 and 3 (SPI1), EXTI0 */
#define BM_PRIO_CAN1_TX 9U       /* refill mailboxes */
#define BM_PRIO_UART_TX 10U      /* DMA1 stream 6 */
#define BM_PRIO_ADC_DMA 11U      /* DMA2 stream 4, 100 Hz scan */
#define BM_PRIO_RTC 12U          /* RTC wake-up and alarm */
#define BM_PRIO_PVD 13U          /* brown-out warning, sets a flag */
#define BM_PRIO_TIM2 14U         /* time base when TIM2 is used */
#define BM_PRIO_SYSTICK 15U      /* SysTick and PendSV */
#define BM_PRIO_TEST 12U         /* memory-to-memory DMA tests, TIM5 LSI */

#endif /* BM_IRQ_PRIO_H */
