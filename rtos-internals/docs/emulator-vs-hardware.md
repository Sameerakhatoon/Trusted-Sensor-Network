# Emulator against hardware: the differences log

Every place where an emulator and the STM32F407 board disagree, or where an
emulator cannot show what the board will, with how it was found. Stage 2
(hardware day) confirms or removes each entry.

## Known before building (from the specs)

| # | Area | Emulator behaviour | On the board | Consequence here |
|---|---|---|---|---|
| K1 | Timing | QEMU and Renode do not model cycle timing, flash wait states or interrupt latency | real cycles | every timing number from an emulator is labelled an estimate; the timing report uses board measurements only |
| K2 | Flash erase | Renode erases instantly | 1 to 2 s stall per 128 KB sector, CPU frozen | ADR-005 maintenance window and NRC 0x78 cannot be timed in emulation (T-LA-08 is a hardware capture) |
| K3 | Power | no current model | 87 mA Run, 0.31 mA Stop (datasheet typicals) | T-PWR-01 to 05 are hardware only |
| K4 | LSI | fixed rate | 17 to 47 kHz | IWDG and RTC timeouts are sized for the whole range |
| K5 | DWT CYCCNT | not modelled by QEMU; Renode needs repo 1's overlay | counts real cycles | the `tk` port reads the counter through `tk_cyc_src`, which the board points at the DWT; on QEMU it reads a constant 0, so switch-time statistics are empty there |
| K6 | NVIC priority bits | QEMU mps2-an386 implements 8 | F407 implements 4 | priorities are always written as shifted values (0x50, 0xF0); the PRIGROUP check computes the implemented bits at run time |

## Found while building

### E1: QEMU SysTick and CMSDK timer disagree under `-icount sleep=off`

Found by T-QEMU-10. With `-icount shift=0,sleep=off`, 1000 kernel ticks of
25,000 SysTick cycles read as 1,999 ticks on CMSDK APB timer 1, which the
board file also clocks at 25 MHz. The same ratio appears with the tick running
normally (control build `tq10_ticking`) and with tickless sleep, so it is the
emulator's timer model, not the kernel. With the default `sleep=on` the two
agree to about 0.3 to 7 percent, varying from run to run, because virtual
time then follows host time while the vCPU sleeps and host scheduling latency
leaks into the guest.

Decision: QEMU tests run with `sleep=off` (deterministic, T-QEMU-11), and
TK-TIM-05 is checked in emulation by comparing the tickless build against the
ticking build on the same reference (`tq10_drift`, difference 0). The absolute
drift check against an independent clock is a hardware test (T-HIL-10, with
the DWT as the reference).

### E2: COUNTFLAG clears on read (a real bug, found on QEMU, applies to silicon)

Found by T-QEMU-10: the first tickless version stopped SysTick with
`SYST_CSR &= ~ENABLE`, a read-modify-write that clears COUNTFLAG (ARMv7-M ARM
B3.3.3), and tested the flag afterwards. Every planned wake looked like an
early wake and the expiry was never accounted. The port now reads CSR once and
stops the counter with a plain write. This would have failed the same way on
the board.

### E3: QEMU `-icount` and WFI

With `sleep=on`, guest time advances in host real time while the CPU is in
WFI. Any timing taken across a WFI in QEMU depends on the host's load. Use
`sleep=off` for anything that compares times.
