# ADR-001: CMake with Ninja, not Make

Status: accepted

## Context
Repos 2 and 3 must link this repo's drivers selectively, for example only flash, CRC, UART and CAN in a 32 KB bootloader.

## Decision
CMake 3.25 or newer with a toolchain file (`cmake/arm-none-eabi.cmake`) and presets. Every driver is its own static library with a `bm::` alias, and `bm_add_firmware()` adds the linker script, map file, `.bin`, `.hex` and the size print to every image.

## Alternatives
Plain Make (simple, used in the courses); Meson.

## Consequences
Consumers use `FetchContent` or `add_subdirectory` pinned to a tag and link `bm::flash` without copying sources. One helper owns every image rule.
