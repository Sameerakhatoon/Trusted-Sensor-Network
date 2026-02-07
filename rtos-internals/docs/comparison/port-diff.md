# Cortex-M4F port against RV32IMAC port

The portable core (`kernel/tk/*.c`) is compiled unchanged for both machines;
only `kernel/port/cm4f` or `kernel/port/rv32` is swapped (TK-RV-01). The
primitives suite `tests/portable/primitives.c` prints the same verdicts on
both (T-QEMU-04 and T-RV-04).

| Concern | Cortex-M4F (`kernel/port/cm4f`) | RV32IMAC M-mode (`kernel/port/rv32`) |
|---|---|---|
| Registers saved by hardware | 8 words, or 26 with an FP frame (ARMv7-M B1.5.7) | none: `trap.S` saves x1, x3 to x31, mepc and mstatus (32 words) |
| Registers saved by software | r4 to r11 and EXC_RETURN, plus s16 to s31 for FP frames | everything above |
| Where the trap handler runs | MSP, set up by hardware on exception entry | a separate `__isr_stack`, switched to by `trap.S` |
| Deferred switch | PendSV at the lowest priority | machine software interrupt: write 1 to the hart's MSIP |
| Synchronous entry | SVC 0, used once to start the first task | `ecall`, used as a synchronous yield (counted by T-RV-03) |
| First task | SVC handler pops a fabricated frame, EXC_RETURN 0xFFFFFFFD | `tk_rv_restore` pops a fabricated frame, MRET with MPIE = 1 and MPP = M |
| Timer | SysTick, 24-bit down counter, reload register | CLINT 64-bit `mtime` and `mtimecmp`, next compare = previous compare + interval |
| 64-bit compare write | not applicable | high word to all ones, low word, high word (TK-RV-07) |
| Critical section | BASEPRI 0x50: priorities 0 to 4 stay live | `mstatus.MIE`: everything masked, no zero-latency band (TK-RV-05) |
| Priority check in `_from_isr` | reads the active exception's priority byte | always true: one interrupt level |
| Nested interrupts | by priority, in hardware | none: MIE stays clear inside the trap |
| Stack guard | MPU region 7, 32 bytes, reprogrammed per switch | none; PMP does not bind M-mode unless the entry is locked (stretch goal: U-mode tasks) |
| Lazy FP | FPCCR.LSPEN, EXC_RETURN bit 4 | out of scope (`rv32imac` has no F); with F, `mstatus.FS` Dirty tracking |
| Cycle counter | DWT CYCCNT, extended to 64 bits in the tick | `mcycle` and `mcycleh`, read high-low-high |
| Tickless | stop SysTick, reload for n ticks, WFI with PRIMASK set | move `mtimecmp` to the n-th boundary, WFI with MIE clear |
| Global pointer | not applicable | `trap.S` reloads gp before calling C: a task may have used it freely |

## What surprised me

- A RISC-V trap saves nothing, so the "frame" is entirely the port's choice.
  The same frame serves the first task start (fabricated), every interrupt
  and every switch, which makes the RV switch path shorter to read than the
  Cortex-M one, but every trap pays for 31 stores.
- Without a priority-capable controller there is no BASEPRI: a kernel
  critical section on this port blocks the timer too. A design that needs a
  zero-latency interrupt on RISC-V needs the PLIC threshold or a CLIC.
- QEMU's ACLINT fires at once if `mtimecmp` is already at or below `mtime`.
  The tick handler computes the next compare from the previous compare, so a
  late handler simply takes the next tick immediately and never drifts
  (T-RV-05 crosses the 32-bit wrap of `mtime` with 200 ticks and 200 traps).

## Test map

| Test | What |
|---|---|
| T-RV-01 `rv01_roundrobin` | boot in M-mode, two equal tasks share the CPU on the machine timer |
| T-RV-02 `rv02_registers` | x1, x3 to x31 survive 300 or more switches per task |
| T-RV-03 `rv03_traps` | timer, MSIP and ecall traps counted by `mcause` |
| T-RV-04 `rv04_primitives` | the portable primitives suite, unmodified |
| T-RV-05 `rv05_mtimecmp_wrap` | 200 ticks across the low-word wrap of `mtime`: no spurious or lost tick |
| T-RV-06 `rv06_tickless` | 1000 ticks with fewer than 100 timer traps, `mtime` agrees within 1 tick |
