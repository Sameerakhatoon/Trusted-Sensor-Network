# Interrupt priority map (ADR-003)

The F407 implements 4 priority bits (RM0090 section 12; NVIC priority bytes
use bits 7 to 4). PRIGROUP is set to 3 at start-up so all four are
preemption bits (FW-OS-02).

Repo 1 owns the map: `bsp/board/irq_prio.h` (pinned at `v0.9.3`), and its
drivers enable their interrupts at these levels. The node follows it and
`hal_nvic_priorities_ok()` checks PRIGROUP and the levels of the interrupts
it depends on (CAN1_RX0, CAN1_SCE, RTC_WKUP, from repo 1's constants) before
the scheduler starts. Spec 6.13 had an earlier map (CAN RX 5, EXTI/DMA 6,
I2C 7, RTC 11); repo 1's table replaced it when its drivers landed.

`configMAX_SYSCALL_INTERRUPT_PRIORITY` = 5 << 4 = 0x50 and
`configKERNEL_INTERRUPT_PRIORITY` = 15 << 4 = 0xF0, so levels 0 to 4 are
never masked by a critical section and must not call FreeRTOS, and levels 5
to 15 may use the `FromISR` calls (repo 1's `BM_PRIO_RTOS_MIN` is 5). tk uses
the same bands (`TK_BASEPRI_MAX` 0x50, PendSV and SysTick 0xF0).

| Level (byte) | Repo 1 name | Sources | Used by the node | RTOS calls |
|---|---|---|---|---|
| 0 (0x00) | `BM_PRIO_FAULTS` | MemManage, BusFault, UsageFault | yes: repo 1's crash capture and the fault hook (FW-FLT-01) | never |
| 1 (0x10) | `BM_PRIO_TIM3_IC` | TIM3 input capture | no (bench only) | never |
| 2 (0x20) | `BM_PRIO_WWDG` | WWDG early wake-up | no (the node uses the IWDG) | never |
| 4 (0x40) | `BM_PRIO_CAN1_SCE` | CAN1 status change, bus-off | yes | never: sets a flag that the CAN task reads |
| 5 (0x50) | `BM_PRIO_I2C1` | I2C1 event and error | yes (BME280) | none in repo 1's driver; the bus mutex is taken in task context |
| 6 (0x60) | `BM_PRIO_CAN1_RX` | CAN1_RX0, CAN1_RX1 | yes | none today (frames go to repo 1's ring, polled every 2 ms); a task notify once repo 1 adds the receive hook |
| 7 (0x70) | `BM_PRIO_UART_RX` | USART2 RX, DMA1 stream 5 | console input only | none |
| 8 (0x80) | `BM_PRIO_SENSOR` | SPI1 DMA2 streams 2 and 3, EXTI0 | yes (LIS3DSH) | none today (polled); a queue send once the FIFO path lands |
| 9 (0x90) | `BM_PRIO_CAN1_TX` | CAN1 TX | yes | none |
| 10 (0xA0) | `BM_PRIO_UART_TX` | USART2 TX DMA1 stream 6 | yes (event log stream) | none |
| 11 (0xB0) | `BM_PRIO_ADC_DMA` | DMA2 stream 4 | no | none |
| 12 (0xC0) | `BM_PRIO_RTC` | RTC wake-up (EXTI 22) and alarm | yes: wakes the core from tickless Stop | none: it only wakes the core |
| 13 (0xD0) | `BM_PRIO_PVD` | PVD (EXTI 16), armed at boot by repo 1 | yes | none: sets a flag and inhibits flash work |
| 14 (0xE0) | `BM_PRIO_TIM2` | TIM2, repo 1's time base (`BM_TIMEBASE` "TIM2") | yes | none |
| 15 (0xF0) | `BM_PRIO_SYSTICK` | SysTick, PendSV | yes | the kernel |

Notes:

- CAN1_SCE sits above BASEPRI on purpose: bus-off must stop transmission
  even inside a critical section. Its handler touches only the driver's
  flags, which keeps ADR-003's rule (nothing above 0x50 calls the kernel).
- I2C1 at 5 is masked by BASEPRI 0x50. Any FreeRTOS call before
  `vTaskStartScheduler` leaves BASEPRI at 0x50, so a blocking I2C transfer
  made after such a call never completes; the node probes the BME280 before
  creating any kernel object (E10 in `docs/emulator-vs-hardware.md`).
- The DMA2 concurrent-access erratum (ES0182 2.2.19) is reviewed before a
  second DMA2 stream is enabled.
