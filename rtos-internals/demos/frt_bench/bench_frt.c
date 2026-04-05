/* bench_frt.c - bench_os.h on FreeRTOS V11.1.0 (static allocation). */
#include <stdint.h>

#include "FreeRTOS.h"
#include "bench_os.h"
#include "semphr.h"
#include "task.h"

const char bos_kernel[] = "freertos";

#define SW 384u
static StaticTask_t tcb[BOS_MAX_TASKS];
static StackType_t stack[BOS_MAX_TASKS][SW];
static void (*fns[BOS_MAX_TASKS])(void);
static unsigned ntasks;
static StaticSemaphore_t sem_buf[BOS_SEM_COUNT];
static SemaphoreHandle_t sems[BOS_SEM_COUNT];

static void tramp(void *arg) { fns[(uintptr_t)arg](); }

void bos_init(void)
{
    for (unsigned i = 0; i < BOS_SEM_COUNT; i++) {
        sems[i] = xSemaphoreCreateBinaryStatic(&sem_buf[i]);
    }
}

void bos_task(const char *name, void (*fn)(void), unsigned prio)
{
    fns[ntasks] = fn;
    (void)xTaskCreateStatic(tramp, name, SW, (void *)(uintptr_t)ntasks, (UBaseType_t)prio,
                            stack[ntasks], &tcb[ntasks]);
    ntasks++;
}

void bos_start(void)
{
    vTaskStartScheduler();
    for (;;) {
    }
}

void bos_yield(void) { taskYIELD(); }
void bos_take(unsigned s) { (void)xSemaphoreTake(sems[s], portMAX_DELAY); }
void bos_give(unsigned s) { (void)xSemaphoreGive(sems[s]); }

void bos_give_from_isr(unsigned s)
{
    BaseType_t woken = pdFALSE;
    (void)xSemaphoreGiveFromISR(sems[s], &woken);
    portYIELD_FROM_ISR(woken);
}
