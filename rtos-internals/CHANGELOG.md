# Changelog

All notable changes are listed here, in the style of Keep a Changelog. The
project follows Semantic Versioning; `v0.x` tags mean "complete and verified in
emulation, hardware verification pending".

## [Unreleased]

### Added
- T-SA-03, the map-file size budget gate, is now enforced. The CI step and the
  README claimed it, but nothing failed on an over-budget image; the link only
  printed memory usage. tools/ci/size_budget.py reads the slot images' load
  segments and fails if flash exceeds 200 KB of the 384 KB slot or main SRAM
  exceeds 96 KB of 128 KB, and lists CCM use; it runs as a ctest in the
  stm32f407 preset. Current images: 69.6 KB flash, 27.2 KB SRAM, 16.1 KB CCM.
- test_m11_tickless_sleep_and_stop_with_rtc_wake: the M11 Me emulator test the
  spec asks for ("enters WFI or Stop and wakes on the RTC" in Renode). It reads
  DID 0xFD24 to show the tickless idle hook runs WFI during idle (Sleep count
  grows, Stop entries stay 0 because 10 ms telemetry caps every idle gap below
  the 30 ms threshold), then drives quiet mode so the node enters Stop and is
  woken by the RTC wakeup timer, asserting the QUIET_WAKE reason and the slept
  time read back from the RTC. Current and wake latency stay hardware (T-PWR).

### Changed
- M13e scenario 05 rerun with vcan up: the node-reset half (reset mid-run,
  flash kept, reboot through the bootloader, back on the bus, the other node
  untouched) passes on real vcan1, and two nodes come up together. E14 is
  diagnosed: the full ISO-TP download over Renode's SocketCAN bridge overruns
  the bxCAN RX FIFO because the bridge hands wall-clock frames to the emulated
  bxCAN in virtual-time bursts the 3-deep FIFO cannot absorb (CAN_RX_LOSS FIFO
  overrun, then ISOTP_ABORT sequence error). Host TX STmin pacing (1, 5, 20 ms)
  does not help; the firmware path is correct and is covered in virtual time by
  test_download_after_a_reset_mid_download and on the board by T-HIL-04 to
  T-HIL-06. The vcan download test keeps its expected-failure mark with the
  precise reason; the differences log E14 entry is rewritten.

### Fixed
- CMake finds Python once, the shared venv first and then python3 on the
  PATH, so signing, logdec_roundtrip, tq12_compare and the Renode pytest
  suites work on a machine without ~/embedded/.venv.
- requirements.txt with the pinned Python packages; CI installs it in every
  job that runs Python (the firmware job installed none), checks out the
  submodules one level deep and unpacks Renode outside the checkout.
- The tree is clang-formatted; .clang-format aligns consecutive macros.
- lint.sh counted "warning" lines where clang-format reports "error:",
  so it always printed 0 findings; it now counts them, checks all of
  kernel/ and app/ except app/generated, and fails on any finding.
- README: 36 hardware tests, not 35.

## [0.3.0]

Stage 1 complete in emulation: the node on repo 1's drivers behind repo 2's
real bootloader, and the whole-system run with repo 4's gateway on vcan
(M13e). Repo 1 at v0.9.6, repo 2 at
v0.2.2. Hardware tests are written and skipped as pending hardware.

### Added
- Event CAN_RX_LOSS: totals of bxCAN FIFO overruns and ring drops, logged
  when they change; the flow-control derivation (BS 8, STmin 1 ms) in
  uds-application.md.
- 0xFD23 layout 2 (the whole 416-byte crash record, 548 bytes), the DID
  mirrors 0xFD01, 0xFD02 and 0xFD10, the boot OK mark, repo 2 v0.2.1's
  confirm-requested bit.
- Emulator differences E11 to E14 (E13 resolved by repo 1's SYSCFG model,
  E14 open).
- Quiet mode (FW-PWR-05, RoutineControl 0xFF02, node_state 8 QUIET): sampling
  paused, NODE_STATUS QUIET, Stop until a CAN frame, motion, console input or
  a timeout; host test and a Renode test on vcan1 (the CAN wake edge is
  simulated on EXTI 0, which a frame does not reach in Renode 1.17).
- T-RENODE-03: signed download, trial boot, health confirm and commit through
  repo 2's dev bootloader in Renode (repo 2's bring-up option A); signed
  slot images (tsnsign, dev image key) and tools/ci/repo2_boot.sh.
- T-RENODE-05: RTOS context in repo 1's crash records through its fault hook,
  for a fault and (repo 1) for a failed BM_ASSERT.
- UDS over the Renode SocketCAN bridge on vcan0 (test_node_vcan.py).
- tools/renode/node_vcan.py: one command starts nodes with given numbers on a
  vcan interface, behind repo 2's bootloader or directly.
- tools/sim/run-node.sh (one-command node start for M13e, with per-node
  reset) and tools/sim/make-update-images.sh (signed update images: slot A and
  B at 0.3.0+3, a bad signature, a rollback below the floor).

### Changed
- The accelerometer runs at 400 Hz from the LIS3DSH FIFO (8-sample watermark,
  one SPI DMA burst each, repo 1 v0.9.5); acc_task wakes per watermark. The
  LIS302DL stays polled at 100 Hz.
- isotp_rx waits on repo 1's CAN RX hook (v0.9.4) instead of polling every
  2 ms.
- Tickless Stop also wakes on CAN (repo 1's BM_WAKE_CAN), is vetoed while
  the console UART is sending or the accelerometer FIFO samples (repo 1 reads
  one watermark per INT1 edge, so edges missed in a Stop stall the FIFO), and
  resynchronises the RTC after the wake.
- The vcan launcher runs one Renode process per node, with a heap cap.
- The fault hook classifies assert (ASSERT, thread or handler by VECTACTIVE)
  and WWDG early wake-up records, and the crash extension is static: on those
  paths the hook runs on the interrupted, possibly nearly full, task stack.
- RTC wake-up and Stop through repo 1's bm_rtc and bm_pwr; the time
  slept is measured on the RTC calendar.
- RID 0xFF01 answers response-pending and runs the image check on the continue
  step, like the erase: the check runs past P2.
- Repo 2 pinned: the board identity comes from its
  lib/layout/tsn_board.h, and the reset cause from the boot share's decoded
  value, mapped onto the CAN contract's encoding in one table.
- Repo 1 pinned at v0.9.5, earlier v0.9.4, v0.9.3, (fault hook on the assert and WWDG paths); IWDG, CAN, accelerometer, BME280 and I2C run on
  repo 1's drivers. Repo 2 pinned; the application links repo 2's
  root key table (tsn::root_keys) instead of a weak all-zero table.

### Fixed
- The application never cleared repo 2's failed-boot counter (RTC_BKP1R,
  SB-REC-06), so the sixth boot since the backup domain was cleared went to
  bootloader recovery with both slots good (M13e round 9). It is cleared once
  the image is confirmed and every task has checked in for three windows.
- 22 FD23 answered NRC 0x31; it now always answers, 01 00 00 00 with no crash
  record, and the first 124 bytes of repo 1's record plus the extension when
  there is one (the DID's 256-byte limit).
- The application answers 22 FD10 (execution mode 0x00), 22 FD01 (boot share)
  and 22 FD02 (boot counters) with repo 2's layouts, as the shared contract
  requires; FD10 got NRC 0x31 and stopped the gateway's update in M13e.
- acc_task's deadline is measured from the watermark interrupt, not from the
  task's wake, so interference that delays the wake shows as a miss (T-FI-02).
- uds_server overran its budget on every download block: TransferData and
  RequestTransferExit now run under the download budget, chosen when the job
  starts, and erase and check run as declared long operations.
- Events of the last second before a commanded reset were lost (the check
  result among them): the ring is flushed before ECUReset and a failed health
  check. DOWNLOAD_START and DOWNLOAD_END are now logged.
- The reset cause read 31 (unknown) under repo 2's bootloader, which clears
  RCC_CSR: it now comes from the boot share when the register is empty.
- The boot priority check failed after the RTC swap (RTC level 12).
- The trial request carries the image digest repo 2 records (SB-META-04), not
  the hash of the bytes received; the bootloader marked such a slot BAD.
- The install check fills the board identity and flash size, so the HW_ID
  check no longer fails.
- NODE_STATUS and the update agent use the running slot (from VTOR), not the
  store's active slot, which still names the old slot during a trial.

## [0.2.0]

### Added
- Cortex-M4F port of tk (PendSV with lazy FPU stacking, SVC start, BASEPRI,
  MPU guard, tickless SysTick) and the QEMU mps2-an386 suites T-QEMU-01 to 11.
- RISC-V RV32IMAC port on QEMU virt, T-RV-01 to 06, the portable primitives
  suite unchanged on both machines.
- tk demos on the Discovery (blinky, primitives, inversion), run in Renode.
- Product firmware on FreeRTOS V11.1.0 for slot A and slot B, consuming repo 1
  and repo 2: telemetry, ISO-TP, UDS, update agent,
  supervision, event log, crash extension, tickless Stop, sensor maths.
- Task-set model and response-time analysis with estimated budgets, CAN
  schedulability analysis, trace and crash tools.
- Renode tests T-RENODE-01, 02, 04 and the T-FI-01, 02 detection logic; the
  update refusal without a boot state.
- 35 hardware tests written and skipped as pending hardware; capture plans,
  power and timing report skeletons.

### Fixed
- SysTick COUNTFLAG read once in tickless sleep; BASEPRI held until the first
  task's PSP is valid; critical-section count reset when MemManage kills a task.

## [0.1.0]

### Added
- The node CAN contract (version 1): IDs, layouts, E2E, DBC, Python module,
  UDS application contract.

### Added
- CMake skeleton with presets for `host`, `qemu-an386`, `qemu-rv32` and
  `stm32f407`; FreeRTOS-Kernel V11.1.0, Unity v2.6.0 and fff v1.1 pinned.
- `tk` kernel core: CLZ ready map, round robin, delays, semaphores, a mutex
  with transitive priority inheritance, queues, event flags with a deferred
  ISR path, stack painting and canaries, run-time statistics.
- Host simulation port and the T-HOST-01 to T-HOST-09 and T-HOST-22 suites.
