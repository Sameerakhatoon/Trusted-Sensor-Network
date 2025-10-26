# stm32-bare-metal

Board support layer for the STM32F407G-DISC1 (STM32F407VGT6, Cortex-M4F, 168 MHz), written from RM0090, DS8626, ES0182 and the ARMv7-M Architecture Reference Manual with no vendor HAL, LL, Cube or CMSIS code. It is the bottom layer of a trusted sensor network node: repo 2 (`secure-bootloader`) links its startup, clock, flash, CRC, UART, CAN and fault code into a 32 KB bootloader, and repo 3 (`rtos-internals`) builds the FreeRTOS application on its drivers, interrupt priority scheme and crash records.

Built for the board from day one and verified in emulation until the board arrives: host unit tests under sanitizers, and the unchanged board image running in Renode with custom peripheral models. Every hardware test is written and skipped in CI as "pending hardware".

## Status

| Milestone | Emulator (Me) | Board (Mh) |
|---|---|---|
| M0 bench, documents, errata | done | pending hardware |
| M1 reset to blinky | done | pending hardware |
| M2 interrupts, time, crash capture | done | pending hardware |
| M3 console, protocol, Renode CI | done | pending hardware |
| M4 SPI, I2C, sensors, recovery | done | pending hardware |
| M5 CAN | done | pending hardware |
| M6 timers, ADC, flash | done | pending hardware |
| M7 watchdogs, RTC, low power | done | pending hardware |
| M8 MPU, full suite | done | pending hardware |

Emulator status at v0.9.6: 29 host test entries, run under ASan and UBSan and again without sanitizers for coverage (every file meets its BM-STD-04 gate), 45 Renode tests in 9 suites, 92 hardware tests written and skipped as pending hardware, 0 cppcheck MISRA and clang-tidy findings, traceability 203 of 203 requirements.

## Build

Requirements: CMake 3.25 or newer, Ninja, the Arm GNU Toolchain (13.x), a host GCC, Python 3.

```bash
cmake --preset fw-debug && cmake --build build/fw-debug
```

```bash
cmake --preset host && cmake --build build/host && ctest --preset host
```

```bash
tools/setup_venv.sh && tools/run_renode_tests.sh
```

`tools/setup_venv.sh` creates `~/.cache/bm-renode-venv` (or the directory given, or `BM_RENODE_VENV`) with `tools/requirements.txt` and the Robot Framework requirements that ship with Renode 1.17; `run_renode_tests.sh` activates it. With no arguments it runs all nine suites in `tests/renode/`, one at a time under `/tmp/embedded-heavy.lock`.

Presets: `fw-debug` (-Og), `fw-release` (-Os, test-automation commands removed, ADR-012), `fw-tim2` (TIM2 time base for FreeRTOS users, ADR-011), `host` (unit tests with ASan, UBSan and coverage).

## Layout

| Directory | Contents |
|---|---|
| `bsp/` | Register headers, core helpers, startup and fault entry, linker script template, clock tree, board pin table and interrupt priority table |
| `drivers/` | One peripheral each; no board knowledge |
| `services/` | Hardware-independent logic: time base, protocol, logging, diagnostics, sensors, supervision |
| `apps/` | Firmware images; only apps own `main()` |
| `tests/` | `host/` Unity tests with register fakes, `renode/` overlay, models and Robot suites, `hil/` pytest suite for the bench |
| `tools/` | `bmtool` host package, crash decoder, size report, checks |
| `docs/` | Requirements, traceability, ADRs, design notes, hardware notes, errata review |

## Using it from another repo

```cmake
include(FetchContent)
FetchContent_Declare(stm32_bare_metal GIT_REPOSITORY ~/embedded/stm32-bare-metal GIT_TAG v0.9.6)
FetchContent_MakeAvailable(stm32_bare_metal)
bm_add_firmware(app SOURCES main.c LIBS bm::uart bm::flash
                FLASH_ORIGIN 0x08020000 FLASH_LENGTH 0x60000 IMAGE_HEADER_SIZE 512)
```

## Licence

Apache-2.0. See `LICENSE` and `NOTICE`.
