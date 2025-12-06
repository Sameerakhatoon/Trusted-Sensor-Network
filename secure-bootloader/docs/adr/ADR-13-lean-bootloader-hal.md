# ADR-13: Repo 1's registers, startup and linker template, with a lean bootloader HAL

Status: Accepted

## Context
The brief asks the bootloader to use repo 1 (stm32-bare-metal) for startup, clocks, UART and flash.
The first complete build did exactly that and measured, with arm-none-eabi-gcc 13.2.1 at `-Os`:

| Build | .text + .data |
|---|---:|
| repo 1's bm_clock, bm_flash, bm_uart (+ bm_dma), UART link on | 37,828 bytes |
| same, UART link off (ADR-04 fallback step 1) | 33,424 bytes |
| same with LTO on everything (not allowed on boot/ and lib/image, FIH) | 31,600 bytes |
| `-Oz` instead of `-Os` | no change |

The gate is 30,720 bytes (SB-SIZE-01) and the hard ceiling is S0 + S1, 32,768 bytes. Monocypher alone is
10.5 KB (vendored unmodified). Repo 1's drivers are written for an application: bm_uart with a DMA
receive ring and a TX ring is 1.3 KB plus 1.1 KB of bm_dma; bm_flash keeps its busy-wait in RAM so
the application's interrupts keep running, 1.2 KB; bm_clock computes the PLL with 64-bit division,
which pulls 0.7 KB of libgcc. None of those features matter in a single-threaded immutable stage.

## Options
1. Grow the bootloader into S2 (ADR-04 fallback step 3): changes the shared flash layout of all four
   repos; not this repo's decision alone.
2. Drop features (golden image, measured boot, CAN): breaks requirements.
3. Keep repo 1's register layer (`bm_regs.h`), GPIO and system helpers, startup code and linker
   template, and write lean bootloader-only equivalents of the clock, flash and UART code.

## Decision
Option 3. `hal/hal_clock.c` (the same 168 MHz tree, no 64-bit math), `hal/hal_flash.c` (x32 erase and
program with read-back, busy-waiting from flash: the CPU just stalls while the single bank is busy,
and the IWDG is kicked before each erase), `hal/hal_uart.c` (an RXNE interrupt ring instead of
circular DMA). The bootloader links repo 1's Reset_Handler, vector table and fault entry directly,
not through `bm_add_firmware`, so `bm_clock` stays out. Repo 1's template is used as is, except
that its 1 KB `.ramfunc` reservation is set to zero (no RAM functions remain).

## Consequences
- Measured result: dev 31,312 bytes (fits S0 + S1), prod without the UART link 30,272 bytes (448
  bytes under the gate), later 30,2xx after small table-driven cuts.
- Repo 1 remains the source of truth for registers and startup; the test images and repo 3 use
  repo 1's full drivers.
- SB-UART-04 (circular DMA reception) is met in purpose, not in letter: the interrupt ring loses no
  byte while hashing at 115200; HIL-06 re-measures 921600 on the board.
- The margin is thin; any growth must come with a measured saving, and CI-04 fails the build
  otherwise.
- Reported to the coordinator: repo 1's flash driver has no TP_FLASHOP operation hook, and its
  bm_diag does not build at `-Os` (an array-bounds warning treated as an error).
