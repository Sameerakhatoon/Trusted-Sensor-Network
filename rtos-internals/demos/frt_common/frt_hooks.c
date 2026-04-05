/* frt_hooks.c - static memory and failure hooks for the FreeRTOS demos. */
#include "FreeRTOS.h"
#include "task.h"
#include "ttest.h"

static StaticTask_t idle_tcb;
static StackType_t idle_stack[configMINIMAL_STACK_SIZE];

void vApplicationGetIdleTaskMemory(StaticTask_t **tcb, StackType_t **stack,
                                   configSTACK_DEPTH_TYPE *words)
{
    *tcb = &idle_tcb;
    *stack = idle_stack;
    *words = configMINIMAL_STACK_SIZE;
}

void vApplicationStackOverflowHook(TaskHandle_t t, char *name)
{
    (void)t;
    T_PRINT("RESULT FAIL %s: stack overflow in %s\n", ttest_name, name);
    board_exit(5);
}

void frt_assert_fail(const char *file, int line)
{
    T_PRINT("RESULT FAIL %s: FreeRTOS assert %s:%d\n", ttest_name, file, line);
    board_exit(3);
}

/* The Discovery board layer seeds tk's stack canaries at init; FreeRTOS
 * images do not link tk, so the call lands here. */
void tk_stack_set_seed(uint32_t seed) { (void)seed; }
