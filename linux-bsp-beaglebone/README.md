# linux-bsp-beaglebone

The Linux gateway of a trusted sensor network: a BeagleBone Black (AM3358)
that collects telemetry from STM32F407 nodes over CAN and pushes signed
firmware updates to them, with its own verified boot and A/B updates.

Built for the BeagleBone Black from day one, verified in QEMU until the
board is on the bench. See the status table below for what ran where.

## What is in here

| Path | What |
|---|---|
| `br2-external/` | Buildroot `BR2_EXTERNAL` tree: BeagleBone production, RT and debug images, and the QEMU `virt` stand-in, generated from shared fragments |
| `kernel/` | devicetree overlays, the AS7341 IIO driver patch series, the `gw-status` and `bugdemo` modules |
| `gatewayd/` | the gateway daemon (C11): CAN telemetry, SQLite store, UDS tester over ISO-TP, node image verification, IIO reader, MQTT uplink |
| `tools/` | build wrappers, PKI scripts, node simulator, test image generator |
| `test/` | QEMU, U-Boot sandbox, hardware (pending) and fault-injection tests |
| `docs/` | ADRs, boot chain, threat model, UDS tester, results |

## Status

Emulator column: what has run on the host or in QEMU. Board column: the
hardware tests are written in `test/hil/` and skipped as "pending hardware".

| Milestone | Emulator (Me) | Board (Mh) |
|---|---|---|
| M0, M1 images | external tree, five defconfigs from shared fragments; QEMU image builds and boots; BBB production image built (: MLO 104,416 bytes, signed FIT, SD and eMMC images, RAUC bundle `gateway-0.0.0.raucb`); QEMU debug image built | pending hardware |
| M2 overlays and buses | composite `am335x-boneblack-gateway.dtb` builds with the three overlays; CAN in QEMU (two kvaser_pci on one bus, and on host vcan0) used by every QEMU and whole-system test | pending hardware |
| M3, M4 AS7341 | six-patch series, each patch W=1 clean, checkpatch --strict and kernel-doc clean; i2c-stub test and KUnit written; sparse needs a newer sparse | pending hardware |
| M5 telemetry | gatewayd host suite passes under ASan and UBSan (decoder against cantools and repo 3's DBC, store, liveness) | pending hardware |
| M6 node updates | UDS tester and image verification: 25 host tests against a fake node modelled on repo 2 v0.2.1, 11 vcan tests against `tools/node_sim.py` (updates, faults, quiet mode, the crash record, lost flow control), and the real node in the whole-system run below | pending hardware |
| M7 verified boot | U-Boot 2026.10 sandbox T-UB-01 to T-UB-04 pass (good FIT, flipped byte, unsigned, image-only and rogue-key signatures, legacy and raw boots); QEMU boots the signed FIT (`sha256,rsa3072:gw-fit-2026+ OK`) to gatewayd ready (T-QEMU-01) | pending hardware |
| M8 A/B | RAUC backend and version hook host tests pass; QEMU power-cut tests written | pending hardware |
| M9 gw-status | driver passes T-QEMU-07 (gpio-sim) | pending hardware |
| M10 RT | RT defconfig and bench written (book chapter 20) | open for stage 2, pending hardware |
| M11 debug | QEMU debug image (KASAN, lockdep, bugdemo) built | KASAN and lockdep runs open for stage 2 |
| M12 supply chain | BBB image: legal-info, CycloneDX SBOM (42 target packages, T-CI-11), cve-check: 236 entries triaged (`docs/results/cve-triage.md`); the 3 affected fixed by version overrides and mitigated by configuration | rebuild and cve-check rerun open for stage 2 |
| M13 MQTT | uplink with mutual TLS (libmosquitto); host tests; T-QEMU-11 written with a test broker, TLS checked on the host | QEMU run open for stage 2 |
| M14 labgrid | strategy and tests written | open for stage 2 |
| Whole system (coordinator's M13e) | `test/system` passes, 5 of 5, with nodes 1 and 2 (, `docs/results/m13e-round12.md`): telemetry, tampered image refused by the gateway, signed update of node 1 through repo 2's real bootloader (trial, commit reset, CONFIRMED), rogue-root image refused by the node, node reset during a download | n/a |

## Open for stage 2

Stage 1 closes with the tag `v0.9.0`. Written but not yet run, or not yet
rebuilt:

- the KASAN and lockdep runs of bugdemo on the QEMU debug image (M11), and
  the BBB debug and RT images (M10, M11);
- a clean BBB and QEMU rebuild with the version overrides (U-Boot tools
  2026.10, OpenSSL 3.6.5, util-linux 2.42.2) and the hardening, then the
  cve-check rerun that shows the 3 affected entries closed (M12);
- T-QEMU-11, the MQTT uplink against a test broker (M13), and labgrid
  driving QEMU (M14);
- M13e on the rebuilt image (round 17), with repo 3's fix for frames lost
  on the way into the emulated node after a reset (scenario 05);
- the 24 h emulated soak (M13e scenario 01 looped, an update every few
  hours);
- every board (Mh) test in `test/hil/`, pending hardware.

The emulated SD card of QEMU 8.2 reads at about 0.3 MB/s (one synchronous
512-byte block read at a time in `hw/sd/sd.c`), so a QEMU boot takes 10 to
15 minutes on the build machine; see `docs/emulator-vs-hardware.md`.

## Build

```sh
tools/pki/mk-fit-key.sh ~/.gw-keys/fit gw-fit-2026 br2-external/board/common/fit/gw-fit-pubkey.dtsi
tools/pki/mkca.sh ~/.gw-keys/pki
tools/br-make.sh qemu_arm_gateway_defconfig      # or bbb_gateway_defconfig
```

Keys live outside the repo (`~/.gw-keys`); a build without them fails.

## Host dependencies

Besides the cross toolchains and the shared Python venv, the build, tests
and lint need these host packages (the CI jobs in `.github/workflows/ci.yml`
install them):

- `libsqlite3-dev` and `libssl-dev` for the gatewayd host build (without
  `libsqlite3-dev`, pass `-DGATEWAYD_SQLITE_TARBALL=...`, see
  `docs/setup...` troubleshooting);
- `clang-format` version 18 and `cppcheck` for `lint` (`tools/check-format.sh`
  requires clang-format 18 explicitly; a newer one formats differently);
- `shellcheck` for the shell-script lint;
- `device-tree-compiler`, `u-boot-tools`, `libgnutls28-dev` for the FIT keys
  and the U-Boot sandbox; `qemu-system-arm` for the QEMU and KUnit suites.

The shared setup script does not install `libsqlite3-dev` or `shellcheck`;
install them separately (`sudo apt-get install libsqlite3-dev shellcheck`).

## Licences

User space and scripts: Apache-2.0 (`LICENSE`). Kernel code: GPL-2.0-only
(`LICENSES/GPL-2.0.txt`), as in-kernel code must be. Bindings:
GPL-2.0-only OR BSD-2-Clause.
