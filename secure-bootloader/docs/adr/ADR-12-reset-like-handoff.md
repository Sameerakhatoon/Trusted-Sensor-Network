# ADR-12: Hand off with a reset-like clock state

Status: Accepted

## Decision
The bootloader may run from the PLL, then restores HSI 16 MHz with the PLL off and the peripherals it
used reset before the jump, so repo 1's `SystemInit` sees the same state as after power-on.
Reconfiguring a PLL that is already the system clock is a classic hang.

## Note (emulator phase)
The bootloader currently runs from HSI 16 MHz during the emulator phase, so the handoff already
leaves the clock tree as at reset. Switching to the 168 MHz PLL is a single `boot_cfg.h` option
measured at HIL-04 (verification time is the only part that benefits).
