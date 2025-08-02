# Changelog

All notable changes are recorded here, in the Keep a Changelog format. The public API is the set of `bm_*` headers, the crash record format and the framed protocol; repos 2 and 3 pin exact tags.

## [Unreleased]

### Added
- Repository skeleton: CMake with presets for firmware (debug, release, TIM2 time base) and host tests, the Arm toolchain file, `bm_add_firmware()`, Apache-2.0 licence, coding standard, ADRs 001 to 014, requirements and traceability tooling, CI workflow and container recipe.
- M0 documents: errata review against ES0182 Rev 18, DS8626 Rev 12 values, pin map checked against UM1472 Rev 9, board revision notes.
- Register layer (`bm_reg.h`) with host fakes, device and core register headers from RM0090 and the ARMv7-M ARM.
- Startup code, vector table, fault entry stubs and the linker script template (CCM stack with a 256-byte guard, `.ramfunc`, `.dma_bss`, `.noinit`, build ID, `.logfmt`).
- Clock tree at 168 MHz with HSI fallback and clock security system handling.
- GPIO, NVIC and EXTI drivers, DMA stream driver, SysTick and TIM2 time base, board pin table.
