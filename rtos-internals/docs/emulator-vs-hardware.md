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

### E4: Renode needs repo 1's overlay for the product image

The stock `stm32f4_discovery-kit.repl` has no CCM RAM: the product's stacks
and kernel objects live there, and the first store faulted ("WriteDoubleWord
to non existing peripheral at 0x1000FFDC"). Repo 1's
`tests/renode/bm-overlay.repl` adds CCM, backup SRAM and the DWT; the
product tests use it unchanged.

### E5: Renode does not restart a slot after a reset

The tests load the slot A ELF and set the vector table offset to 0x08020200
by hand, as repo 2's bootloader would. After an IWDG or software reset the
CPU fetches from address 0, where no bootloader is loaded, so a test can
check what happens up to the reset (T-RENODE-04, T-FI-01) but not the
reboot. With repo 2's bootloader image loaded at 0x08000000 the reboot path
becomes testable (T-RENODE-03, T-RENODE-05).

### E6: the boot-state store is empty in emulation

Renode's flash starts erased, so lib/bootstate has no valid record and
correctly refuses `bs_mark_empty`: the update path answers NRC 0x22. On the
board the bootloader writes the first record; in emulation that needs repo
2's bootloader or a provisioning step.

### E7: Renode's DWT counts instructions

The overlay's CYCCNT advances by executed instructions, not cycles with
wait states. The fault-injection busy loops and the overrun budgets work,
but every cycle count from Renode is an estimate.

### E8: interim drivers (ADR-012)

CAN, SPI, I2C, IWDG and RTC are register-level shims in `app/hal/node_hal.c`
until repo 1's drivers exist. In Renode the accelerometer and BME280 are not
attached, so both sensors report absent and the frames carry
not-available values; that path is the one the board takes when a sensor is
unplugged (T-HIL-08).

### E9: Renode's BME280 model and pressure

With repo 1's I2C driver and Renode's BME280 model, temperature and humidity
come back as set (25.00 C, 60.2 %RH), but pressure does not: setting the
model's Pressure property to 101.325 gives about 51.6 kPa, and 1013.25 gives
about 1012 kPa. The mismatch is not a unit factor, so the model's inverse of
the compensation and the datasheet formulas disagree. The firmware's
compensation matches Bosch's worked example (T-HOST-16); the Renode test
checks pressure for plausibility only, and T-HIL-01 checks it on the board.

### E10: BASEPRI before the scheduler (a real bug, found in Renode)

Any FreeRTOS call before vTaskStartScheduler leaves BASEPRI at 0x50, because
the port starts uxCriticalNesting at a non-zero value. The node created the
I2C mutex before probing the BME280, which masked repo 1's interrupt-driven
I2C at priority 5: chip ID 0 and 40 s of timeouts. Sensors are now probed
before the first kernel call. This would have failed the same way on silicon.

### E11: Renode does not route CAN or motion edges to EXTI (quiet mode)

Found with quiet mode (FW-PWR-05). On the board the falling edge of a frame's
start bit on CAN1 RX (PD0) reaches EXTI 0 while repo 1 lends it to CAN for a
Stop, and the LIS3DSH's motion state machine drives INT2 (PE1) on EXTI 1. In
Renode 1.17 a frame reaches the CAN controller model but never moves PD0, and
PD0 in its alternate function does not reach EXTI 0 (repo 1's difference 31);
the LIS3DSH model runs no motion state machine and its INT2 is not wired. The
vcan launcher therefore makes both edges on the EXTI lines itself ("can-edge
N", "motion N"), and the quiet-mode test says so. The timeout wake is real in
emulation. The CAN wake through the transceiver, the motion wake and the Stop
current are hardware tests (T-HIL-13). The launcher also holds PD0 high, the
recessive level the transceiver holds, since repo 1's Stop reports a dominant
RX as a wake at once.

### E12: an idle Renode machine's virtual time runs ahead of the host

Found by repo 4's whole-system run (M13e): the node dropped its programming
session twice in one download without a reset. With every CPU idle, Renode by
default advances virtual time to the next event at once; a node waiting one
second of host time for the gateway's next TransferData could see more than
its 5 s session timeout pass. A test with 4 s of virtual time between blocks
shows the node's own timer is right. The launcher sets `emulation
SetGlobalAdvanceImmediately false`, so an idle node keeps pace with the host.
On the board there is one clock and no such effect.

### E13: one accelerometer FIFO overrun every 100 ms under the vcan launcher

Resolved in repo 1 ( with the FIFO drain). Repo 1's Renode
platform had no SYSCFG EXTI multiplexer, so every port's pin 0 fed EXTI line 0
at once: with CAN1 RX (PD0) held recessive by the vcan launcher, PE0's
accelerometer edges were hidden behind PD0's level, and the FIFO was read only
by repo 1's stall check, overrunning each time. The same mix-up lost received
CAN frames: a 2050-byte TransferData over the kernel's ISO-TP socket failed on
its first block (no flow control within N_Bs, the node logging ISOTP_ABORT),
which is what repo 4's whole-system run saw after a reset mid-download
(scenario 05). With repo 1's SYSCFG model, 8 blocks pass at 1 ms and at 5 ms
between consecutive frames, with no accelerometer overruns and no CAN_RX_LOSS
events. My earlier explanation, a periodic stall in the emulation, was wrong:
repo 1 measured its model at exactly 400 Hz, and the evidence that pointed at a
stall (losses under the launcher only) fits the multiplexer just as well.

### E14: the vcan SocketCAN bridge bursts frames into the bxCAN RX FIFO (pending hardware)

M13e scenario 05 is a launcher reset part-way through a download, then a new
download. With vcan0 and vcan1 up, the scenario was rerun on the v0.3.0 images
and split into its parts.

What passes in emulation:

- The node-reset half, the heart of E14: the launcher resets one node mid-run,
  its flash (slots and the boot store) survives, it reboots through repo 2's
  bootloader and comes back on the bus, and the other node never resets. This
  runs on real vcan1 in `test_launcher_resets_one_node_and_keeps_its_flash`,
  and two nodes come up together in
  `test_launcher_two_nodes_through_the_bootloader_on_vcan1`.
- The full download after a reset, paced in virtual time: an in-Renode tester
  resets the node after 3 blocks of a download, and a fresh download completes
  and passes the check (`test_download_after_a_reset_mid_download`). This tester
  injects one consecutive frame per millisecond of the node's virtual time, so
  the bxCAN never sees a burst.

What does not pass, and why it is an emulation limit, not a firmware bug:

- The full download over the host's kernel ISO-TP socket through Renode's
  SocketCAN bridge (`test_download_on_vcan_after_a_launcher_reset_mid_download`)
  loses a received consecutive frame during the transfer. The node logs
  CAN_RX_LOSS with a bxCAN FIFO overrun (not a software ring drop) and then
  ISOTP_ABORT event 2, a sequence error from the gap the lost frame leaves; the
  gateway's socket returns ECOMM (no flow control within N_Bs). The gateway
  paces frames by host wall-clock time, but the SocketCAN bridge hands them to
  the emulated bxCAN on the node's virtual timeline, where they arrive in
  bursts the 3-deep hardware RX FIFO cannot absorb. Forcing the host transmit
  STmin to 1 ms, 5 ms or 20 ms does not prevent the overrun (it is burst
  delivery, not a steady rate that exceeds the drain), and it happens with and
  without `nice`. On the real 500 kbit/s bus a consecutive frame cannot arrive
  before the previous one is on the wire (about 260 us at minimum), so repo 1's
  RX ISR drains each FIFO mailbox between frames and no overrun occurs.

Conclusion: the firmware recovery path and the node-reset behaviour are both
verified in emulation; the sustained gateway-path download over vcan belongs to
hardware (T-HIL-04 to T-HIL-06), because Renode's SocketCAN bridge cannot pace
wall-clock frames onto the node's virtual timeline. The vcan download test is
kept as an expected failure with this reason, not loosened.
