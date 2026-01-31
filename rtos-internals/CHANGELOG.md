# Changelog

All notable changes are listed here, in the style of Keep a Changelog. The
project follows Semantic Versioning; `v0.x` tags mean "complete and verified in
emulation, hardware verification pending".

## [Unreleased]

### Added
- CMake skeleton with presets for `host`, `qemu-an386`, `qemu-rv32` and
  `stm32f407`; FreeRTOS-Kernel V11.1.0, Unity v2.6.0 and fff v1.1 pinned.
- `tk` kernel core: CLZ ready map, round robin, delays, semaphores, a mutex
  with transitive priority inheritance, queues, event flags with a deferred
  ISR path, stack painting and canaries, run-time statistics.
- Host simulation port and the T-HOST-01 to T-HOST-09 and T-HOST-22 suites.
