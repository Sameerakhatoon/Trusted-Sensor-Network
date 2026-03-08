/*
 * FreeRTOSConfig.h - FreeRTOS V11.1.0 for the comparison demos (frt_bench,
 * frt_inversion) on QEMU mps2-an386 and the Discovery. The product's own
 * configuration is app/os/FreeRTOSConfig.h; this one keeps only what the
 * demos need, with the same interrupt band as tk (BASEPRI 0x50).
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#ifndef FRT_CPU_HZ
#define FRT_CPU_HZ 25000000u /* mps2-an386 SYSCLK */
#endif
#ifndef FRT_TICK_HZ
#define FRT_TICK_HZ 1000u
#endif
#ifndef FRT_PRIO_BITS
#define FRT_PRIO_BITS 4
#endif

#define configCPU_CLOCK_HZ FRT_CPU_HZ
#define configTICK_RATE_HZ FRT_TICK_HZ
#define configUSE_PREEMPTION 1
#define configUSE_TIME_SLICING 1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 1
#define configUSE_TICKLESS_IDLE 0
#define configMAX_PRIORITIES 8
#define configMINIMAL_STACK_SIZE 160
#define configMAX_TASK_NAME_LEN 12
#define configTICK_TYPE_WIDTH_IN_BITS TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD 1

#define configPRIO_BITS FRT_PRIO_BITS
#define configKERNEL_INTERRUPT_PRIORITY 0xF0u
#define configMAX_SYSCALL_INTERRUPT_PRIORITY 0x50u

#define configSUPPORT_STATIC_ALLOCATION 1
#define configSUPPORT_DYNAMIC_ALLOCATION 0
#define configUSE_MUTEXES 1
#define configUSE_RECURSIVE_MUTEXES 0
#define configUSE_COUNTING_SEMAPHORES 1
#define configUSE_TASK_NOTIFICATIONS 1
#define configUSE_QUEUE_SETS 0
#define configQUEUE_REGISTRY_SIZE 0
#define configUSE_TIMERS 0
#define configUSE_EVENT_GROUPS 0
#define configUSE_STREAM_BUFFERS 0
#define configCHECK_FOR_STACK_OVERFLOW 2
#define configUSE_MALLOC_FAILED_HOOK 0
#define configUSE_IDLE_HOOK 0
#define configUSE_TICK_HOOK 0
#define configUSE_TRACE_FACILITY 0
#define configENABLE_BACKWARD_COMPATIBILITY 0

#define INCLUDE_vTaskDelay 1
#define INCLUDE_xTaskDelayUntil 1
#define INCLUDE_uxTaskPriorityGet 1
#define INCLUDE_xTaskGetSchedulerState 1
#define INCLUDE_xTaskGetCurrentTaskHandle 1

/* the boards' vector tables name the CMSIS handlers */
#define vPortSVCHandler SVC_Handler
#define xPortPendSVHandler PendSV_Handler
#define xPortSysTickHandler SysTick_Handler

void frt_assert_fail(const char *file, int line);
#define configASSERT(x)                                                                            \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            frt_assert_fail(__FILE__, __LINE__);                                                   \
        }                                                                                          \
    } while (0)

#endif /* FREERTOS_CONFIG_H */
