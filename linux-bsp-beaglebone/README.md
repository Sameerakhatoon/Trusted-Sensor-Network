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

## Build

```sh
tools/pki/mk-fit-key.sh ~/.gw-keys/fit gw-fit-2026 br2-external/board/common/fit/gw-fit-pubkey.dtsi
tools/pki/mkca.sh ~/.gw-keys/pki
tools/br-make.sh qemu_arm_gateway_defconfig      # or bbb_gateway_defconfig
```

Keys live outside the repo (`~/.gw-keys`); a build without them fails.

## Licences

User space and scripts: Apache-2.0 (`LICENSE`). Kernel code: GPL-2.0-only
(`LICENSES/GPL-2.0.txt`), as in-kernel code must be. Bindings:
GPL-2.0-only OR BSD-2-Clause.
