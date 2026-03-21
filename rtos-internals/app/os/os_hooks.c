/*
 * os_hooks.c - FreeRTOS adaptation for the node: static memory for the idle
 * and timer tasks (FW-OS-05), the assert and stack-overflow paths into a
 * crash record (FW-OS-03, FW-OS-04, FW-FLT-03), the 64-bit run-time counter
 * (FW-OS-06), the trace hooks (FW-OS-07, TA-TRC-01, TA-REL-02) and tickless
 * Stop (FW-PWR-01 to 04). No port file is modified (FW-OS-01).
 */
#include <string.h>

#include "FreeRTOS.h"
#include "can_ids.h"
#include "events.h"
#include "node.h"
#include "node_hal.h"
#include "supervise.h"
#include "task.h"

/* ---- static memory for the kernel's own tasks ------------------------------ */

static StaticTask_t idle_tcb __attribute__((section(".ccm_bss")));
static StackType_t idle_stack[configMINIMAL_STACK_SIZE] __attribute__((section(".ccm_bss")));
static StaticTask_t timer_tcb __attribute__((section(".ccm_bss")));
static StackType_t timer_stack[configTIMER_TASK_STACK_DEPTH] __attribute__((section(".ccm_bss")));

void vApplicationGetIdleTaskMemory(StaticTask_t **tcb, StackType_t **stack,
                                   configSTACK_DEPTH_TYPE *depth)
{
    *tcb = &idle_tcb;
    *stack = idle_stack;
    *depth = configMINIMAL_STACK_SIZE;
}

void vApplicationGetTimerTaskMemory(StaticTask_t **tcb, StackType_t **stack,
                                    configSTACK_DEPTH_TYPE *depth)
{
    *tcb = &timer_tcb;
    *stack = timer_stack;
    *depth = configTIMER_TASK_STACK_DEPTH;
}

/* ---- faults that the RTOS detects ----------------------------------------- */

void node_assert_failed(const char *file, int line)
{
    (void)file;
    node_fatal(FAULT_CLASS_ASSERT, (uint32_t)line);
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    (void)name;
    node_fatal(FAULT_CLASS_STACK_OVERFLOW, uxTaskGetTaskNumber(task));
}

void node_yield_from_isr(bool woken) { portYIELD_FROM_ISR(woken ? pdTRUE : pdFALSE); }

/* ---- 64-bit cycle counter ------------------------------------------------- */

static uint32_t cyc_hi, cyc_last;

uint64_t node_cycles(void)
{
    uint32_t now = hal_cycles32();
    if (now < cyc_last) {
        cyc_hi++; /* CYCCNT wraps every 25.6 s at 168 MHz; called at least every tick */
    }
    cyc_last = now;
    return ((uint64_t)cyc_hi << 32) | now;
}

/* ---- trace hooks ------------------------------------------------------------ */

static uint32_t in_stamp;
volatile uint8_t g_trace_current;

void trace_switched_in(uint32_t n)
{
    in_stamp = hal_cycles32();
    g_trace_current = (uint8_t)(n & 0xFFu);
    uint8_t tid = (uint8_t)(n & 0xFFu);
    hal_trace_task(tid > 7u ? 7u : tid);
}

/* The overrun check runs here: it only adds and compares (TA-REL-02). */
void trace_switched_out(uint32_t n)
{
    uint32_t ran = hal_cycles32() - in_stamp;
    uint32_t id = n >> 8; /* task_id_t is kept in the upper byte of the task number */
    if (id < TASKSET_COUNT && g_mon[id].budget_cycles != 0u) {
        if (mon_switched_out(&g_mon[id], ran)) {
            evlog_put(&g_log, EV_OVERRUN, EVL_WARN, (uint8_t)(n & 0xFFu), id, g_mon[id].job_cycles);
        }
    }
}

/* Account the slice that is running now (called at a job's end, before the
 * deadline check, so an overrun is reported no later than the miss of the
 * same job, TA-REL-04). */
void trace_account_running(void)
{
    taskENTER_CRITICAL();
    uint32_t now = hal_cycles32();
    uint32_t ran = now - in_stamp;
    in_stamp = now;
    uint32_t n = uxTaskGetTaskNumber(xTaskGetCurrentTaskHandle());
    uint32_t id = n >> 8;
    if (id < TASKSET_COUNT && g_mon[id].budget_cycles != 0u && mon_switched_out(&g_mon[id], ran)) {
        evlog_put(&g_log, EV_OVERRUN, EVL_WARN, (uint8_t)(n & 0xFFu), id, g_mon[id].job_cycles);
    }
    taskEXIT_CRITICAL();
}

void trace_tick(void)
{
    hal_trace_tick();
    (void)node_cycles();
}

uint8_t node_current_trace(void) { return g_trace_current; }

/* ---- tickless Stop (6.24) --------------------------------------------------- */

#define SYST_CSR (*(volatile uint32_t *)0xE000E010u)
#define SYST_CVR (*(volatile uint32_t *)0xE000E018u)

void node_suppress_ticks_and_sleep(uint32_t idle_ticks)
{
    /* PRIMASK, so the wake interrupt is not taken before the tick is fixed */
    __asm volatile("cpsid i" ::: "memory");
    if (eTaskConfirmSleepModeStatus() == eAbortSleep) {
        __asm volatile("cpsie i" ::: "memory");
        return;
    }
    uint32_t idle_ms = idle_ticks * (1000u / configTICK_RATE_HZ);
    /* No tickless Stop while the accelerometer FIFO samples: during a Stop
     * EXTI 0 serves the CAN wake and watermark edges are missed; afterwards
     * the FIFO holds more than one watermark, INT1 stays high, and repo 1
     * (reading one watermark per rising edge) never sees another edge. Found
     * in Renode: a stall that fed itself through 50 ms idle gaps. Quiet mode
     * sleeps in Stop and restarts the FIFO on the wake. */
    pwr_plan_t plan = pwr_decide(idle_ms, g_node.uds_vetoes |
                                              (hal_can_tx_pending() ? PWR_VETO_CANTX : 0u) |
                                              (hal_uart_busy() ? PWR_VETO_UART : 0u) |
                                              (g_node.acc_fifo ? PWR_VETO_DMA : 0u),
                                 TASKSET_STOP_THRESHOLD_MS, 5577u);
    if (plan.mode != PWR_STOP) {
        __asm volatile("dsb\n wfi\n isb"); /* Sleep: SysTick keeps the time */
        g_node.pwr_ms[1]++;
        __asm volatile("cpsie i" ::: "memory");
        return;
    }
    SYST_CSR &= ~1u; /* SysTick stops in Stop anyway (ADR-004) */
    g_node.pwr_stop_entries++;
    /* repo 1's bm_pwr_stop restores HSE and the PLL before returning, so no
     * task runs on HSI (FW-PWR-03) */
    uint32_t slept = hal_stop_sleep(plan.ms);
    if (slept + 4u >= plan.ms) { /* within one calendar step of the request */
        g_node.pwr_wake_rtc++;
    } else {
        g_node.pwr_wake_other++;
    }
    g_node.pwr_ms[2] += slept;
    if (!g_wdg.starved) {
        hal_iwdg_kick(); /* FW-WDG-06: only while the supervisor's verdict is healthy */
    }
    uint32_t ticks = slept * configTICK_RATE_HZ / 1000u;
    if (ticks >= idle_ticks) {
        ticks = idle_ticks - 1u; /* the restarted SysTick supplies the last one */
    }
    vTaskStepTick(ticks);
    SYST_CVR = 0u;
    SYST_CSR |= 1u;
    __asm volatile("cpsie i" ::: "memory");
}

/* ---- repo 1's fault hook (FW-FLT-01, FW-FLT-02, FW-FLT-06) ----------------
 * Called by repo 1's fault handlers after the base crash record is committed
 * to backup SRAM, on the 512-byte emergency stack with the fault active.
 * RAM reads only: the current task's handle, name and number are plain
 * getters that touch no kernel list; nothing blocks or schedules. Repo 1
 * reseals the record's CRC afterwards. */
#include "bm_diag.h"

void node_crash_ext_fill(uint8_t fault_class, bool handler_mode);

void node_fault_hook(bm_crash_record_v1 *rec, const uint32_t *frame, uint32_t exc_number)
{
    /* Runs on the fault stack for a fault, but on the interrupted stack for
     * a failed BM_ASSERT (frame NULL, exc_number 0 in thread mode) and the
     * WWDG early wake-up (exc_number 16): the current task's stack may be
     * nearly full, so no locals beyond a few words and no deep calls. */
    (void)frame;
    TaskHandle_t cur = xTaskGetCurrentTaskHandle();
    uint32_t n = cur != NULL ? uxTaskGetTaskNumber(cur) : 0u;
    memset(rec->context, 0, sizeof rec->context);
    if (cur != NULL) {
        const char *name = pcTaskGetName(cur);
        for (int i = 0; i < 12 && name[i] != 0; i++) {
            rec->context[i] = name[i];
        }
    }
    rec->context[12] = (char)(n & 0xFFu);        /* trace ID */
    rec->context[13] = (char)((n >> 8) & 0xFFu); /* task index (taskset.yaml order) */
    rec->context[14] = (char)exc_number;         /* VECTACTIVE */
    rec->context[15] = 'R';
    uint8_t cls;
    bool handler;
    if (rec->reason == BM_CRASH_ASSERT) {
        cls = FAULT_CLASS_ASSERT;
        handler = exc_number != 0u; /* an assert inside an ISR */
    } else if (rec->reason == BM_CRASH_WDG_EARLY) {
        cls = FAULT_CLASS_WDG_STARVATION;
        handler = false; /* the WWDG ISR itself; the interrupted context is in frame */
    } else {
        cls = exc_number == 4u ? FAULT_CLASS_MEMMANAGE
            : exc_number == 5u ? FAULT_CLASS_BUSFAULT
            : exc_number == 6u ? FAULT_CLASS_USAGEFAULT
                               : FAULT_CLASS_HARDFAULT;
        handler = exc_number < 3u || exc_number > 6u;
    }
    node_crash_ext_fill(cls, handler); /* the 128-byte extension, .noinit */
}

void node_fault_hook_register(void) { bm_diag_set_fault_hook(node_fault_hook); }
