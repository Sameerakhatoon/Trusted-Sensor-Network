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
| M3, M4 AS7341 | six-patch series, each patch W=1 clean, checkpatch --strict and kernel-doc clean; T-QEMU-06 (driver on i2c-stub) passes, KUnit written; sparse needs a newer sparse | pending hardware |
| M5 telemetry | gatewayd host suite passes under ASan and UBSan (decoder against cantools and repo 3's DBC, store, liveness) | pending hardware |
| M6 node updates | UDS tester and image verification: 47 updater host tests against a fake node modelled on repo 2 v0.2.1, 11 vcan tests against `tools/node_sim.py` (updates, faults, quiet mode, the crash record, lost flow control), and the real node in the whole-system run below | pending hardware |
| M7 verified boot | U-Boot 2026.10 sandbox T-UB-01 to T-UB-04 pass (good FIT, flipped byte, unsigned, image-only and rogue-key signatures, legacy and raw boots); QEMU boots the signed FIT (`sha256,rsa3072:gw-fit-2026+ OK`) to gatewayd ready (T-QEMU-01) | pending hardware |
| M8 A/B | RAUC backend and version hook host tests pass; QEMU power cuts: T-FI-01 (10 cuts during an install) and T-FI-04 (10 cuts around mark-good) pass; T-FI-05 (cut during telemetry) is open, see below | pending hardware |
| M9 gw-status | driver passes T-QEMU-07 (gpio-sim), including the long-press uevent and GET_STATE | pending hardware |
| M10 RT | QEMU RT image boots PREEMPT_RT to `running` and a 60 s cyclictest smoke run completes (T-RT-SMOKE, `docs/results/latency.md`; emulator numbers are host noise); BBB RT and PREEMPT defconfigs | real latency pending hardware |
| M11 debug | QEMU debug image (outline KASAN, lockdep, kmemleak, ftrace): `bugdemo.ko` gives the lockdep AB-BA report, KASAN slab-out-of-bounds and use-after-free, and the oops, on a boot whose own dmesg is clean ( `docs/results/debug-builds.md`; about 94 min per boot under TCG) | KASAN and lockdep on the board pending hardware |
| M12 supply chain | clean BBB rebuild with the version overrides: cve-check reports none of the 3 affected entries, and nothing new is shipped (`docs/results/cve-rerun.md`; triage in `cve-triage.md`); legal-info and CycloneDX SBOM | pending hardware |
| M13 MQTT | uplink with mutual TLS (libmosquitto): T-QEMU-11 passes against a test broker ( `docs/results/mqtt-captures/`) | pending hardware |
| M14 labgrid | labgrid drives QEMU: boot to shell, power cut and reboot, 2 passed | SD mux and relay pending hardware |
| M15 OTA (stage 2 addition) | hawkBit DDI over mutual TLS, `rauc-hawkbit-updater`, RAUC install into B and confirm, untrusted bundle refused: T-QEMU-OTA 2 passed ( `docs/results/ota-captures/`) | real transport pending hardware |
| Whole system (coordinator's M13e) | round 17 on repo 3 v0.3.0: `test/system` 5 of 5 (, `docs/results/m13e-round17.md`): telemetry, tampered image refused by the gateway, signed update through repo 2's real bootloader, rogue-root image refused by the node, node reset during a download (the reset half and the full download after it) | n/a |

## Stage 2 (tag v0.9.1)

Stage 2 ran every remaining emulator test and fixed every review finding
(`docs/stage2-open.md`, each with its commit and test). The runs found
seven product bugs the host tests could not see, all fixed with a test
(the last one verified on the host only, see T-FI-05 below):
scripts stored without their exec bit (gw-health failed and rebooted every
image), the network never configured (udev renamed eth0), the
OTA client's certificate keys, the debug images' missing `bootcmd`,
`run-latency.sh` without cpufreq, inline KASAN breaking ftrace, and one
timestamp used for both node liveness (monotonic) and stored samples (wall
clock).

Still open:

- QEMU T-FI-05 (power cut during telemetry). Its runs found that stored
  sample times did not share one clock: the gateway's own samples (node 0,
  every second) were stamped with monotonic time and the nodes' with wall
  time, and the same frame time also fed node liveness. Fixed,
  with host tests (`test_liveness_and_sample_clocks`;
  ctest 6 of 6), but no QEMU run of T-FI-05 has passed on the final image:
  the last run was,, and the work stopped while
  an outside process held the Windows host at 100 % CPU, slowing every
  emulated boot 2 to 5 times. The same load made the stage 2 reruns of the
  system suite and M13e on the clock-fix images time out (T-QEMU-09/10
  UDS replies, M13e boot); both passed on a quiet host before (M13e 5 of 5
 , `test_qemu_system.py` 9 of 9 across its runs), and the
  clock fix does not touch the update path;
- every board (Mh) test in `test/hil/`, pending hardware; the eMMC variant
  needs a board;
- the 24 h emulated soak (`tools/soak-qemu.py`), not run: not needed for
  this tag;
- the SBOM `version` field of an overridden package still shows
  Buildroot's version (the CPE is right, so cve-check is);
- one unexplained systemd freeze seen once on the old inline-KASAN debug
  image, not reproduced;
- `bugdemo.ko` is built without DWARF, so the oops decodes to the function
  and offset but not to a source line.

Every QEMU run takes `/tmp/gw-qemu.lock`, one at a time. The emulated SD
card of QEMU 8.2 reads at about 0.3 MB/s (one synchronous 512-byte block
read at a time in `hw/sd/sd.c`): a production image reaches login in about
2 minutes on a quiet host, but 10 to 40 minutes with a build or another
QEMU beside it, and the KASAN debug kernel takes about 40 minutes; see
`docs/emulator-vs-hardware.md`.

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
