# Emulator against hardware: the differences log

Every place where Renode and the STM32F407 Discovery differ, how it was found, and what this repo does about it. Rule: fix the model, not the firmware (05-emulator-first-plan.md). Where a difference cannot be modelled, a named hook in the board or driver layer handles it and is listed here. Entries marked "pending hardware" are confirmed or removed when the board arrives.

| # | Difference | Found by | Handling | Status |
|---|---|---|---|---|
| 1 | Stock `stm32f4.repl` has no CCM RAM at 0x10000000. The startup code puts the stack there, so the first push faults. | Spec research; overlay written before the first run | `bm-overlay.repl` adds 64 KB of mapped memory. Renode does not model that CCM is on the D-bus only (no DMA, no execution); the DMA driver's address check and the MPU XN region enforce it in firmware instead. | modelled |
| 2 | SRAM declared as 256 KB instead of 128 KB, so an overrun past 0x2001FFFF would not fault | Spec research | Overlay resizes `sram` to 0x20000. | modelled |
| 3 | No backup SRAM at 0x40024000 | Spec research | Overlay adds 4 KB of mapped memory. It keeps its contents across a machine reset, like the battery-backed domain. Retention with BRE off in Standby is not modelled (HIL-RTC-03). | modelled, retention pending hardware |
| 4 | No DWT; CYCCNT reads as zero, so every `bm_wait_reg()` bound would rely on its iteration cap | Spec research | Overlay adds `Miscellaneous.DWT` at 168 MHz. Renode derives CYCCNT from executed instructions, so cycle counts are not performance data. | modelled, numbers pending hardware |
| 5 | SysTick ran from a fixed 72 MHz and the timers from 10 MHz, regardless of the RCC configuration | First blinky run: the SysTick reload of 168000 - 1 gave a 2.3 ms tick | Overlay sets `systickFrequency` 168 MHz and the timer frequencies 84 MHz (APB1) and 168 MHz (APB2). The model does not follow RCC changes, so code running on the HSI fallback sees wrong timing in Renode only. | modelled for the 168 MHz tree |
| 6 | RCC model accepts HSEON and PLLON and sets the ready bits at once; CSSON is ignored ("unhandled bits") | First blinky run log | Nothing to do for the normal path. The clock security system cannot fire in Renode; FI-CLK-01 runs on hardware. | pending hardware |
| 7 | Flash interface ignores the ART bits (ICRST, DCRST, PRFTEN, ICEN, DCEN) and keeps only LATENCY | First blinky run log | Firmware reads LATENCY back as BM-CLK-02 requires; the cache bits cannot be checked in Renode. | pending hardware |
| 8 | Erase and program complete instantly | Spec research | Timeouts are sized from DS8626 Table 40 maximums anyway (rule 5). HIL-FLASH-01 measures the real times. | pending hardware |
| 9 | No ADC model on this platform | Spec research | Python ADC stub (`tests/renode/models/adc_stub.py`). | modelled (logic only) |
| 10 | No WWDG model | Spec research | Python WWDG stub. | modelled (registers and EWI only) |
| 11 | RCC_CSR reset flags not modelled | Spec research | A bus hook in `bm_models.resc` keeps the flags in the monitor and sets them on reset. | modelled |
| 12 | STM32DMA drops CIRC and HTIE | Spec research (lab `23-gap-robust-drivers/01-dma`) | See the DMA entry once measured. | to be confirmed |
| 13 | LSI frequency is a constant in Renode; silicon is 17 to 47 kHz | DS8626 Table 35 | Watchdog and RTC timeouts are computed from the measured LSI on hardware. | pending hardware |
| 14 | CAN model has no error counters, bus-off or bit timing | Spec research | Error-confinement tests are hardware-only (HIL-CAN-03, FI-CAN-*). | pending hardware |
| 15 | No current measurement | by nature | `docs/power/budget.md` uses DS8626 typicals until HIL-PWR-05. | pending hardware |
