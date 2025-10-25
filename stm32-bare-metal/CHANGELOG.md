# Changelog

All notable changes are recorded here, in the Keep a Changelog format. The public API is the set of `bm_*` headers, the crash record format and the framed protocol; repos 2 and 3 pin exact tags.

## [0.9.6]

Verified at the tag: 45 Renode tests in 9 suites (run per suite on ports 34571 and 34572); 29 host test entries with ASan and UBSan and on the host-cov build, every file at its coverage gate; debug, release and TIM2 images without warnings; 0 cppcheck and clang-tidy findings; traceability 203 requirements and 244 tests, 0 errors.

### Fixed
- LIS3DSH FIFO stall (found by repo 3): the watermark handler read one watermark's worth per INT1 edge, so after a missed edge INT1 stayed high and sampling stalled. It now drains the whole fill level (FIFO_SRC FSS) and repeats while WTM stays set (bounded), and after any wake `bm_pwr_stop()` replays owned EXTI lines whose latched source is at its active level (`bm_exti_replay_active()`). UT-ACC-08, UT-PWR-07, RN-ACC-04.
- Repo 3 item E13 (one FIFO overrun every 100 ms under its vcan launcher): Renode had no SYSCFG, so PD0 held recessive hid PE0's edges on EXTI 0. The new `BmStm32Syscfg.cs` model routes each EXTI line from the port EXTICR selects; repos 2 and 3 get it through `bm-node.repl`. RN-ACC-05; RN-PWR-03 and RN-PWR-04 now wake on real PA3 and PD0 edges (differences 22 and 31 modelled).

### Changed (check before moving a pin from 0.9.5)
- FIFO callbacks carry the drained count: at least the watermark, up to 31.
- `bm_acc_bus_t` gains an optional third member `rerun` (positional initialisers must add it; NULL keeps the old behaviour with a synchronous bus).
- New EXTI functions `bm_exti_replay_active()` and `bm_exti_pend_soft()`.
- `tools/run_renode_tests.sh` takes the shared lock per suite, runs each suite under a watchdog in its own process group and accepts `BM_UART_PORT` and `BM_PORT_B`; every suite has a Robot Test Timeout.

## [0.9.5]

Verified at the tag: 43 Renode tests in 9 suites; 29 host test entries with ASan and UBSan and on the host-cov build, every file at its coverage gate; debug, release and TIM2 images without warnings; 0 cppcheck and clang-tidy findings; traceability 203 requirements and 240 tests, 0 errors.

### Added
- LIS3DSH 400 Hz output and FIFO watermark mode for an RTOS consumer (BM-ACC-07): `init(400, 2)` sets CTRL_REG4 0x7F; the new `acc_ops_t` member `enable_fifo(watermark, cb, ctx)` (watermark 1 to 31) sets stream mode and the watermark interrupt on INT1, and each watermark interrupt reads FIFO_SRC and then one DMA burst of watermark x 6 bytes, calling `bm_acc_fifo_cb_t` at `BM_PRIO_SENSOR` with n samples in mg and the OVRN flag. The LIS302DL returns `BM_ERR_UNSUPPORTED`. UT-ACC-03 to UT-ACC-07, RN-ACC-02, RN-ACC-03.
- `bm_acc_stats_t` appends `fifo_bursts`, `fifo_overruns` and `fifo_skipped`.
- TEST_RUN `acc_fifo` (id 68): a 400 Hz watermark run for a given time, optionally with EXTI0 masked first, then data ready at 100 Hz again.
- The Renode LIS3DSH model has the 32-entry FIFO, FIFO_CTRL and FIFO_SRC, and produces samples on a LimitTimer at the ODR in virtual time.

- CAN wake from Stop (`BM_WAKE_CAN`): CAN1 RX is PD0, which can only reach EXTI 0, owned by the accelerometer INT1 (PE0). For the length of the Stop `bm_pwr_stop()` lends EXTI 0 to PD0 (falling edge) through the new `bm_exti_handover()` and gives it back with its callback through `bm_exti_restore()` before interrupts run, whatever woke the core; a latched INT1 edge missed meanwhile is served once through a software pending flag and the NVIC. INT1 events are not seen during that Stop, and the frame that wakes the core is lost while the clocks restart. UT-PWR-05, RN-PWR-04.

### Changed (check before moving a pin from 0.9.4)
- `acc_ops_t` has a new member before `name`; code that fills the struct positionally must add it.
- Data ready and the FIFO watermark exclude each other on INT1: enabling one turns the other off. `bm_acc_on_drdy()` does nothing until one of them is enabled, and `bm_acc_probe()` forgets the INT1 mode and the motion wake.
- Enabling data ready after the LIS3DSH motion wake keeps INT2_EN (CTRL_REG3 0xD8, it was 0xC8, which turned the wake output off).
- In FIFO mode the stall check in `bm_acc_poll()` waits 50 ms plus one watermark period and then reads the FIFO; `drdy_stalls` counts stalls in both modes.
- `BM_SPI_DMA_MAX` is 192 (it was 64), so one transfer holds a 31-sample FIFO burst; SPI_XFER accepts up to 192 bytes.
- `bm_pwr_stop()` reports a pin wake source that is already at its active level when armed (accelerometer INT2 high, UART RX low, CAN RX dominant) without entering Stop. An edge that came while the core was awake between two Stops used to be lost, and a latched source never makes another: RN-PWR-02 failed intermittently at 0.9.4 for this reason. UT-PWR-06.
- `bm_exti_dispatch()` also serves lines marked pending in software by `bm_exti_restore()`.
- The `bm_pwr_stop()` header no longer says the driver flushes the UART and resynchronises the RTC; the caller does both.

## [0.9.4]

### Added
- CAN RX hook for an RTOS (repo 3): `bm_can_set_rx_hook(hook, ctx)`, registered before `bm_can_init()`. Called once per CAN1 RX0 or RX1 interrupt entry, in interrupt context at level 6, after the entry's frames are in the software ring and the head is published; `pending` is the ring count, or `BM_CAN_RXQ_LEN` when frames were dropped in that entry. NULL disables it; with no hook the driver behaves as before. UT-CAN-06, RN-CAN-03.
- `bm_can_receive_ex()` also returns the FIFO of a frame, and `bm_can_filter_index(fifo, fmi)` maps a filter match index back to the filter passed to `bm_can_init()`; the header documents that fmi is numbered per FIFO.
- TEST_RUN `can_rx_hook` (id 67) reports the test agent's hook counters.

### Not added
- A CAN wake source for Stop: CAN1 RX is PD0, which needs EXTI line 0, already owned by the accelerometer INT1 line on PE0. Waiting for a decision on the shared pin map.

## [0.9.3]

Verified at the tag (v0.9.3): 39 of 39 Renode tests in 8 suites; 29 host test entries with ASan and UBSan and on the host-cov build, every file at its coverage gate; debug, release and TIM2 images without warnings; 0 cppcheck and clang-tidy findings; traceability 228 tests, 0 errors. BLD-REPRO-01 (tools/repro_check.sh, run after tagging and recorded here): bl_subset.bin, blinky.bin, main_return.bin and test_agent.bin identical across two builds from different directories, build IDs equal (test_agent fd6d72dfc7dcd37b66c5b7823ae32f50ce8a3179).

### Changed (check before moving a pin from 0.9.2)
- `BM_PWR_PLS_2V9` now has RM0090's value for the 2.9 V level, 7 (it was 6, the 2.8 V level). `bm_pwr.h` carries the whole PWR_CR PLS table as `BM_PWR_PLS_2V0` to `BM_PWR_PLS_2V9`; the firmware's own threshold is `BM_PWR_PLS_FW` (PLS 101, 2.84 V falling typical, DS8626 Table 19).
- Backup domain contract: BKP8R holds the supervision breadcrumb and BKP9R the bench test flags (marker 0xBE in the top byte), and backup SRAM 0x400 to 0x4FF, the unused tail of the crash area after the 416-byte record, is a test area (`bm_bkp_map.h`). Repos 2 and 3 must not use these.
- GET_INFO appends `dbgmcu_cr` (4 bytes) at the end of its reply; the layout version stays 1 and earlier fields are unchanged.
- ITM log records are COBS-framed and 0x00-delimited (they were raw bytes).
- Coverage is measured on a new `host-cov` preset (the host tests without sanitizers) and `tools/coverage.sh` now fails the build when a file is below its BM-STD-04 threshold; the sanitizers keep running the whole suite in their own CI job.

### Added
- The RTOS fault hook (`bm_diag_set_fault_hook`) also runs on a failed `BM_ASSERT` and on the WWDG early wake-up, with the same API (frame NULL for an assert, exception number 16 for the WWDG).
- A full crash ring keeps its newest 8 records: they are copied to RAM, the sector is erased and they are written back before the new record (ADR-005 records the power-cut trade-off). UT-FLT-04, FI-FLT-09 (host and bench), HIL-FLT-03 updated.
- `bm_sup_lsi_calibrate()` measures the LSI at boot and applies it to the IWDG reload and the RTC prescaler (UT-WDG-03, UT-RTC-03).
- The PVD is armed at boot (`bm_sup_pvd_enable()`); its handler sets a flag, flushes the log ring (`bm_log_flush()`) and inhibits new flash operations (`bm_flash_set_inhibit()`). UT-PWR-03.
- Stop routes the accelerometer (PE1, EXTI 1) and UART RX (PA3, EXTI 3) wake lines through SYSCFG and EXTI and releases them after the wake; the LOWPOWER command programs the accelerometer's motion detector first. UT-PWR-04, RN-PWR-02, RN-PWR-03.
- The 38 bench TEST_RUN commands the HIL suite calls (ids 29 to 66, `apps/test_agent/bench_cmds.c`), with host tests for parsing and dispatch and a check that the bmtool `TR` table matches the firmware enums.
- Host tests for the timer, ADC, watchdog, RTC, GPIO, NVIC and EXTI drivers and for the error paths of the ring, the protocol and the BME280 driver; every file now meets its coverage gate.

### Fixed
- `bm_can_timing()` multiplied the bit rate by the prescaler in 32 bits, which wraps to zero at extreme rates and divided by zero (UT-CAN-05). The calculator moved into `drivers/can/bm_can_timing.c`.
- The bmtool `TR` table listed five names the firmware never served and named id 19 `sleep` instead of `mpu_regions_ext`.

## [0.9.2]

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
