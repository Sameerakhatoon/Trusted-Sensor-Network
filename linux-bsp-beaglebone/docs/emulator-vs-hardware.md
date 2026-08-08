# Emulator against hardware: the differences log

The repo is written for the BeagleBone Black and verified first on the QEMU
`virt` stand-in (spec section 8a and `05-emulator-first-plan.md`, rule 5:
keep a differences log). This file records every place where the emulator
and the board differ, how the difference was found, and what the board run
must confirm.

Rules the repo follows:

- The same kernel source and configuration base run in both places
  (Linux 7.3.4, `omap2plus_defconfig` plus `linux-base.fragment`); board
  differences live only in `board/bbb/` and `board/qemu/` fragments,
  devicetrees and `run-qemu.sh`.
- No emulator `#ifdef` in product code. Where behaviour differs, the
  product code handles both (for example the LED written from a work item,
  which works for sleeping and non-sleeping GPIO controllers).
- Every hardware test is written now and skipped with "pending hardware".

No row below has been confirmed on the board yet. The QEMU image builds and
boots (10 to 15 minutes, row 5); where "How found" names a test or a run,
the QEMU column is observed, otherwise it describes the configuration.

## Differences

| # | Area | BeagleBone Black | QEMU stand-in | Effect on what QEMU can prove | How found | Status |
|---|---|---|---|---|---|---|
| 1 | Machine | AM3358, Cortex-A8, 1 core, 512 MB DDR3L | `virt,highmem=off,gic-version=2`, Cortex-A15, 1 core, 1024 MB | CPU timing, cache behaviour and memory pressure differ; the debug kernel's KASAN shadow has more room in QEMU | spec 7.1; `run-qemu.sh` | pending hardware |
| 2 | Boot ROM and SPL | ROM reads SYSBOOT, loads `MLO` from raw offsets or FAT, SPL inits DDR and loads `u-boot.img` | none: QEMU starts `u-boot.bin` with `-bios` | MLO placement, the second MLO copy (BSP-BOOT-06, T-FI-06), DDR init and the SPL size (ADR-0011) are untested | spec 8a | pending hardware |
| 3 | U-Boot control DTB | built into `u-boot.img` from `am335x-boneblack` plus the key | `qemu_arm` selects `OF_HAS_PRIOR_STAGE`; the DTB (machine dump plus key) is passed with `-dtb` | whoever starts QEMU chooses the FIT key; the key-in-U-Boot path of the board is not exercised | U-Boot 2026.10 build refused `OF_SEPARATE` for `qemu_arm` | pending hardware |
| 4 | CAN controller | DCAN1, `c_can_platform`, 24 MHz clock, fixed message-object split | two `kvaser_pci` (SJA1000) cards on one emulated `can-bus`; `can0` for gatewayd, `can1` for `node_sim.py` | no bit timing on the wire, no error counters, no bus-off, no ACK errors, no RX overruns from message objects; `gw-can-up` retries without `sample-point` if the driver refuses it | spec 8a; `linux-qemu.fragment`, `run-qemu.sh` | pending hardware |
| 5 | Storage | micro SD on MMC0 (OMAP HSMMC); eMMC on MMC1 | `sdhci-pci` with `sd-card`, a raw image file | same partitions and environment offsets, but no flash translation layer and no device-name question between SD and eMMC. Speed: QEMU 8.2's `sd-card` reads one 512-byte block per synchronous `blk_pread()` (`hw/sd/sd.c`, CMD18), about 0.3 MB/s on the build machine with ADMA, SDMA or PIO and any drive cache or aio option, so a boot to a settled system takes 10 to 15 minutes. The QEMU overlay sets `DefaultDeviceTimeoutSec=20min` and `DefaultTimeoutStartSec=10min`; boot-time numbers (BSP-BOOT-05) come from the board only | `run-qemu.sh`, `board/qemu/genimage-sd.cfg`; speed measured with `dd` in the guest and read from the QEMU 8.2.2 source (,) | pending hardware |
| 6 | Power cuts | USB relay cuts 5 V; an SD card can tear a sector, reorder writes or lose FTL state | `SIGKILL` of QEMU on a persistent image; writes stop at a clean sector boundary and may sit in the host page cache | T-FI-01 to T-FI-05 in QEMU prove the logic of the environment, RAUC and SQLite paths, not the card | spec 8a; `test/qemu/test_ab_update.py` docstring | pending hardware |
| 7 | GPIO for gw-status | `gpio-omap`, does not sleep, may support hardware debounce | `gpio-sim`, can sleep, no hardware debounce | the driver had to write the LED from a work item instead of the hrtimer callback; the 20 ms software debounce path runs in QEMU, the hardware path only on the board | found while writing the driver | pending hardware |
| 8 | AS7341 sensor | real part on I2C2 at 400 kHz, SMUX, integration, INT on gpio1_14 | `i2c-stub` register file at 0x39: no SMUX, no integration, no interrupt | `test/guest/as7341-stub.sh` runs a shell loop that clears SMUXEN (ENABLE bit 4) after the driver sets it and keeps AVALID (STATUS2 bit 6) set; register sequences and the ABI are proven, sensor behaviour is not; stopping the loop exercises the `-EIO` path | spec 6.7 and 7.1; the test script | pending hardware |
| 9 | Health check | AS7341 required | `health.conf`: `REQUIRE_IIO=0`, `REQUIRE_MQTT=no` | QEMU trial boots are judged without the sensor | `board/qemu/rootfs-overlay/etc/gatewayd/health.conf` | pending hardware |
| 10 | Watchdog | WDT1 (`omap_wdt`), re-armed by U-Boot, owned by systemd | none on `virt`; systemd runs without one | U-Boot's watchdog autostart and systemd's `RuntimeWatchdogSec` are untested in QEMU; on the board T-HIL-44 (`test/hil/test_watchdog_and_phy.py`) checks both and that a system that stops kicking resets | `linux-qemu.fragment` comment | pending hardware |
| 11 | Pinmux and overlays | three overlays on real pads (DCAN1, AS7341 INT, LED, button, trace pin) | one overlay, `qemu-gw-status.dtso`, on the dumped machine DT | BBB overlays are only compiled into the composite DTB and the FIT; pin values are checked on the board (`docs/hw/pinmux.md`) | spec 8a | pending hardware |
| 12 | Real-time behaviour | single-core Cortex-A8, PREEMPT_RT variant | TCG emulation | no latency numbers come from QEMU; `cyclictest` there is a smoke test only | spec 6.11, 8a | pending hardware |
| 13 | Clock and RTC | RTC present, no backup battery: time is wrong after a power cut until NTP | PL031 RTC fed from the host clock | the "certificate not yet valid" case of the MQTT uplink does not appear in QEMU; gatewayd waits for `systemd-timesyncd` either way | spec 6.13 gotchas | pending hardware |
| 14 | Network | `cpsw` Ethernet | `virtio-net` with user networking | no PHY, link or MAC address behaviour in QEMU; on the board T-HIL-45 (`test/hil/test_watchdog_and_phy.py`) checks the PHY, 100/full link, the eFuse MAC across a power cycle and link loss and recovery | `run-qemu.sh` | pending hardware |
| 15 | FIT contents | base DTB and three overlays, load 0x82000000 | dumped `virt` DTB and one overlay, RAM at 0x40000000 | same key, same configuration name, same verification code | `board/qemu/fit/gateway.its` | pending hardware |
| 16 | The node | STM32F407 running repo 2's bootloader and repo 3's application | `tools/node_sim.py` in the guest (Python, `AF_CAN` and `CAN_ISOTP`) | the simulator follows the contracts as written; real timing (flash erase stalls of 1 to 2 s per sector) is modelled with 0x78 sequences, not measured | spec 8a;. The whole-system run (`test/system`) uses the real thing instead: repo 3's application behind repo 2's bootloader in Renode on host vcan0 | pending hardware |
| 17 | Host CAN | n/a | host `vcan` and `can-isotp` are missing from the WSL kernel used so far | tests marked `vcan` skip with "pending vcan" | `test/conftest.py` | resolved : vcan0, vcan1 and can-isotp available; `test/vcan` passes |
| 18 | Node wake from Stop | the STM32 wakes on a falling edge of CAN RX (EXTI 0); the first frame is lost while the clocks restart (repo 1 HIL-PWR-03) | Renode does not route CAN RX edges to EXTI 0; repo 3's launcher injects the edge with `can-edge N` on its stdin | quiet mode (`gwctl quiet`/`wake`) is proven for the gateway's side (heartbeat paused and resumed, wake on a node's timeout) with `tools/node_sim.py` on vcan (`test_quiet_*_on_vcan`); the wake edge, Stop current and wake latency only on the bench (`test_hil_m13_quiet_stop_current_and_wake_latency`) | repo 3, the coordinator's decision | pending hardware |
| 19 | Time on the node | real time | Renode virtual time; with a node idle it may jump ahead of host time (repo 3 found its 5 s S3 expiring between TransferData blocks; its launcher now runs with `SetGlobalAdvanceImmediately false`) | session drops in emulation are not node defects until they reproduce with that setting; the gateway restarts at the erase either way | M13e rounds 12 to 14 | emulator setting changed |

## Known gaps from the specs (cannot be emulated here)

From spec section 8a, "What the emulator cannot prove", and
`05-emulator-first-plan.md`:

- The AM335x boot ROM, SPL/MLO placement and the redundant MLO copy
  (T-FI-06).
- Pinmux and devicetree overlays on real pins (T-HIL-04).
- DCAN bit timing, error counters and bus-off recovery (T-HIL-15, T-FI-07).
- I2C rise time, pull-up values and stuck buses (T-LA-02).
- The real AS7341: light, saturation, SMUX timing, the interrupt line
  (T-HIL-18 to T-HIL-23, T-HIL-43).
- Real-time latency numbers (T-HIL-33 to T-HIL-35, T-LA-05). Real-time
  results come from the board only.
- SD card behaviour under power cuts (T-FI-01 to T-FI-05 with the relay).
- Node flash erase stalls on silicon; Renode completes erases instantly on
  the node side.
- Whole-system emulation with repos 2 and 3 in Renode (spec 8a, M6 Me) is
  not set up yet; `node_sim.py` stands in for the nodes.

## How to add an entry

When a QEMU run or a board run disagrees with the other, add a row: what
differs, what it means for the tests, how it was found (test ID and date,
or commit), and its status. When the board confirms a row, change the
status to "confirmed on hardware" with the log path under
`test/results/<date>/`.
