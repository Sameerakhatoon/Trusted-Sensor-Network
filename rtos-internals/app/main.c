/*
 * main.c - node product firmware start-up (spec 6.13 start-up sequence).
 *
 * Repo 1's Reset_Handler has already copied .data and the CCM sections,
 * zeroed .bss, left .noinit and backup SRAM alone, set VTOR to this slot's
 * vector table and run its early clock setup.
 */
#include <string.h>

#include "FreeRTOS.h"
#include "bm_clock.h"
#include "bm_uart.h"
#include "events.h"
#include "node.h"
#include "node_hal.h"
#include "task.h"

int boot_glue_init(uint8_t *node_number, uint8_t *active_slot, bool *trial);
void node_sensors_init(void);
void node_log_init(void);
void node_fault_hook_register(void);

#define SCB_AIRCR (*(volatile uint32_t *)0xE000ED0Cu)

int main(void)
{
    /* 2. reset cause, latched before anything else can reset the flags */
    g_node.reset_cause = hal_reset_cause();
    node_log_init();            /* 5. recover the event ring before anything logs */
    node_fault_hook_register(); /* RTOS context in repo 1's crash records */
    /* 3. watchdog from here on (FW-WDG-04) */
    hal_iwdg_start();
    /* 4. clocks to 168 MHz, FPU (CPACR set by repo 1), all priority bits
     * preemption bits (FW-OS-02) */
    if (bm_clock_init() != BM_CLK_OK) {
        g_node.degraded |= 8u; /* time base degraded */
    }
    SCB_AIRCR = (0x05FAu << 16) | (3u << 8);
    hal_pins_init();
    hal_dwt_init();
    bm_uart_cfg_t uc = {.baud = 115200u};
    if (bm_uart_init(&uc, NULL, NULL) != BM_OK) {
        g_node.degraded |= 4u; /* no console: log storage degraded */
    }
    static const char banner[] = "rtos-internals node firmware 0.2.0\r\n";
    (void)bm_uart_write(banner, sizeof banner - 1u);
    /* 6. boot state from repo 2: node number, slot, trial */
    g_node.node = 1;
    (void)boot_glue_init(&g_node.node, &g_node.active_slot, &g_node.trial);
    g_node.state = g_node.trial ? NODE_STATE_TRIAL : NODE_STATE_RUNNING;
    g_node.confirmed = !g_node.trial;
    if (g_node.trial) {
        hal_leds(LED_TRIAL, 0);
    }
    /* 8. drivers; failures become degraded flags, never a stopped boot */
    hal_rtc_init();
    node_sensors_init();
    /* 9. every task, queue and timer, statically */
    node_tasks_create();
    /* 10. NVIC priorities against the map, then the scheduler */
    if (!hal_nvic_priorities_ok()) {
        node_log(EV_ASSERT, EVL_FATAL, __LINE__, 0);
    }
    vTaskStartScheduler();
    for (;;) {
    }
}
