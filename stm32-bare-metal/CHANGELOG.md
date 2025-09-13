# Changelog

All notable changes are recorded here, in the Keep a Changelog format. The public API is the set of `bm_*` headers, the crash record format and the framed protocol; repos 2 and 3 pin exact tags.

## [Unreleased]

### Fixed
- Crash record lost when the copy to the flash ring failed: `bm_diag_init()` marked the backup SRAM record consumed and counted it whatever `ring_store()` returned. It now consumes and counts the record only once it is in the ring, so the next boot retries it (host test UT-FLT-01 retry case).
- Two Renode tests in `m4_sensors.robot` shared the ID RN-I2C-02; the stuck-SDA recovery test is now RN-I2C-03 and traces to BM-I2C-08 and BM-I2C-09.
- `docs/emulator-vs-hardware.md`: the ADC row named a Python stub that the C# model replaced; the firmware bugs list now includes the Stop wake source, WWDG handler and ADC re-arm bugs.

## [0.9.1]

### Added
- Fault hook for an RTOS (FW-FLT-01, requested by repo 3): `bm_diag_set_fault_hook()` registers a function that the HardFault, MemManage, BusFault and UsageFault paths (and NMI and unhandled vectors) call after the crash record is built in backup SRAM and before the panic line and the reset. It receives the record, the stacked frame (NULL when the frame failed validation) and the exception number from ICSR.VECTACTIVE, may write task context into `rec->context`, and the record is resealed afterwards. With no hook registered the behaviour is unchanged. Host test `test_fault_hook`.

### Fixed
- Host register fake: a register preset with `bm_fake_put()` before the driver first touched its peripheral created a second, overlapping block, so driver writes and `bm_fake_get()` saw different storage. `bm_fake_periph()` now reuses a block that already covers the range.

## [0.9.0]

Complete for the board, verified in emulation (milestones M0e to M8e). Hardware verification (Mh) pending.

### Added
- Drivers for SPI1, I2C1 with the recovery ladder, bxCAN, timers (PWM, input capture, LSI measurement), ADC1 with DMA, IWDG and WWDG, RTC and backup SRAM, and low-power modes; accelerometer and BME280 services; watchdog supervision.
- Renode models (LIS3DSH, F4 ADC, WWDG), overlay wiring fixes and suites M4 to M8; HIL, logic-analyzer and fault-injection suite skipped as pending hardware; build, reproducibility, SVD, size, static-analysis and traceability tools.

### Fixed
- Fault emergency stack overflow, Stop wake-source race, WWDG handler not linked, ADC re-arm, UART half-transfer lap detection.

### Known gaps
- Host coverage is under the BM-STD-04 thresholds for several drivers (total 70.9 percent line).

## [0.1.0]

First tag for repos 2 and 3 to pin: startup, linker template, clocks, GPIO, NVIC, EXTI, DMA, UART, framed protocol, tokenized logging, flash, hardware CRC, MPU, crash records and reset cause are usable. Verified in Renode (M1 to M3 suites) and by host unit tests; hardware verification pending.

### Added
- Repository skeleton: CMake with presets for firmware (debug, release, TIM2 time base) and host tests, the Arm toolchain file, `bm_add_firmware()`, Apache-2.0 licence, coding standard, ADRs 001 to 014, requirements and traceability tooling, CI workflow and container recipe.
- M0 documents: errata review against ES0182 Rev 18, DS8626 Rev 12 values, pin map checked against UM1472 Rev 9, board revision notes.
- Register layer (`bm_reg.h`) with host fakes, device and core register headers from RM0090 and the ARMv7-M ARM.
- Startup code, vector table, fault entry stubs and the linker script template (CCM stack with a 256-byte guard, `.ramfunc`, `.dma_bss`, `.noinit`, build ID, `.logfmt`).
- Clock tree at 168 MHz with HSI fallback and clock security system handling.
- GPIO, NVIC and EXTI drivers, DMA stream driver, SysTick and TIM2 time base, board pin table.
