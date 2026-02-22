# Interrupt priority map (ADR-003, spec 6.13)

The F407 implements 4 priority bits (RM0090 section 12; NVIC priority bytes
use bits 7 to 4). PRIGROUP is set to 3 at start-up so all four are
preemption bits (FW-OS-02); `hal_nvic_priorities_ok()` checks PRIGROUP and
the map below before the scheduler starts. Values are the raw shifted bytes.

| Band | Priority (byte) | Sources | Kernel calls |
|---|---|---|---|
| zero latency | 0 to 4 (0x00 to 0x40) | faults and NMI (repo 1's capture) | never |
| kernel aware | 5 (0x50) | CAN1_RX0, CAN1_SCE | `xQueueSendFromISR` |
| kernel aware | 6 (0x60) | EXTI0 (accelerometer), DMA2 Stream0 (SPI1 RX) | task notify |
| kernel aware | 7 (0x70) | DMA1 Stream0, I2C1 event and error | task notify |
| kernel aware | 8 (0x80) | CAN1_TX | |
| kernel aware | 10 (0xA0) | USART2 and its DMA (log stream) | |
| wake only | 11 (0xB0) | RTC_WKUP (EXTI 22) | none: it only wakes the core |
| kernel | 15 (0xF0) | SysTick, PendSV | kernel |

`configMAX_SYSCALL_INTERRUPT_PRIORITY` = 5 << 4 = 0x50 and
`configKERNEL_INTERRUPT_PRIORITY` = 15 << 4 = 0xF0. tk uses the same bands
(`TK_BASEPRI_MAX` 0x50, PendSV and SysTick 0xF0). The DMA2 concurrent-access
erratum (ES0182 2.2.19) is reviewed before a second DMA2 stream is enabled.
