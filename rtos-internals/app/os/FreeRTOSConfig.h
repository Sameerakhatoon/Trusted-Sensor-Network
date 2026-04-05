/*
 * FreeRTOSConfig.h - product configuration (spec 6.13, FW-OS-01 to 07).
 * FreeRTOS-Kernel V11.1.0, portable/GCC/ARM_CM4F, unmodified.
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>

#include "task_config.h"

/* ---- clock and tick ------------------------------------------------------ */
/* repo 1 clock driver: HSE 8 MHz, PLL 168 MHz */
#define configCPU_CLOCK_HZ                      168000000u
#define configTICK_RATE_HZ                      TASKSET_TICK_HZ
#define configUSE_PREEMPTION                    1
#define configUSE_TIME_SLICING                  1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 1 /* CLZ, as in tk */
#define configUSE_TICKLESS_IDLE                 2 /* own Stop-mode suppression (6.24) */
#define configEXPECTED_IDLE_TIME_BEFORE_SLEEP   2
#define configMAX_PRIORITIES                    13 /* 0 idle, 1..11 application, 12 timer */
#define configMINIMAL_STACK_SIZE                160
#define configMAX_TASK_NAME_LEN                 12
#define configTICK_TYPE_WIDTH_IN_BITS           TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                 1

/* ---- interrupt priority bands (ADR-003, FW-OS-02) ------------------------- */
#define configPRIO_BITS                              4
#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY      15
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY 5
#define configKERNEL_INTERRUPT_PRIORITY              (15 << 4)
#define configMAX_SYSCALL_INTERRUPT_PRIORITY         (5 << 4)

/* ---- objects and memory (ADR-007, FW-OS-05) --------------------------------- */
#define configSUPPORT_STATIC_ALLOCATION       1
#define configSUPPORT_DYNAMIC_ALLOCATION      0
#define configUSE_MUTEXES                     1
#define configUSE_RECURSIVE_MUTEXES           0
#define configUSE_COUNTING_SEMAPHORES         1
#define configUSE_TASK_NOTIFICATIONS          1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES 1
#define configUSE_QUEUE_SETS                  0
#define configQUEUE_REGISTRY_SIZE             0
#define configUSE_TIMERS                      1
#define configTIMER_TASK_PRIORITY             TASKSET_PRIO_TIMER /* 12: above the application */
#define configTIMER_QUEUE_LENGTH              8
#define configTIMER_TASK_STACK_DEPTH          256
#define configUSE_EVENT_GROUPS                1
#define configUSE_STREAM_BUFFERS              0

/* ---- checks and hooks (FW-OS-03, FW-OS-04) ---------------------------------- */
#define configCHECK_FOR_STACK_OVERFLOW       2
#define configUSE_MALLOC_FAILED_HOOK         0
#define configUSE_IDLE_HOOK                  0
#define configUSE_TICK_HOOK                  0
#define configRECORD_STACK_HIGH_ADDRESS      1
#define configUSE_TRACE_FACILITY             1
#define configUSE_STATS_FORMATTING_FUNCTIONS 0
#define configENABLE_BACKWARD_COMPATIBILITY  0

void node_assert_failed(const char *file, int line);
#define configASSERT(x)                                                                            \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            node_assert_failed(__FILE__, __LINE__);                                                \
        }                                                                                          \
    } while (0)

/* ---- run-time statistics from the extended DWT counter (FW-OS-06) ---------- */
#define configGENERATE_RUN_TIME_STATS 1
#define configRUN_TIME_COUNTER_TYPE   uint64_t
uint64_t node_cycles(void);
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS() ((void)0)
#define portGET_RUN_TIME_COUNTER_VALUE()         node_cycles()

/* ---- API inclusion ---------------------------------------------------------- */
#define INCLUDE_vTaskDelay                  1
#define INCLUDE_xTaskDelayUntil             1
#define INCLUDE_vTaskSuspend                1
#define INCLUDE_uxTaskGetStackHighWaterMark 1
#define INCLUDE_xTaskGetCurrentTaskHandle   1
#define INCLUDE_eTaskGetState               1
#define INCLUDE_xTimerPendFunctionCall      1
#define INCLUDE_xTaskGetIdleTaskHandle      1
#define INCLUDE_xTaskGetSchedulerState      1

/* ---- port handler names: repo 1's vector table uses the CMSIS names ---------- */
#define vPortSVCHandler     SVC_Handler
#define xPortPendSVHandler  PendSV_Handler
#define xPortSysTickHandler SysTick_Handler

/* ---- tickless Stop (FW-PWR-01) ---------------------------------------------- */
void node_suppress_ticks_and_sleep(uint32_t idle_ticks);
#define portSUPPRESS_TICKS_AND_SLEEP(x) node_suppress_ticks_and_sleep(x)

/* ---- trace macros: pins and per-job accounting (FW-OS-07, TA-TRC-01) -------- */
#include "trace.h"

#endif /* FREERTOS_CONFIG_H */
