# Trusted Sensor Network

A small network of sensor nodes that update their own firmware securely and
survive a power cut mid update. STM32F407 nodes report over CAN to a
BeagleBone Black Linux gateway. Firmware is signed on the developer machine,
flows through the gateway into each node, and is checked at every hop. The
whole system is built for the real boards and verified in emulation (Renode,
QEMU and the U-Boot sandbox) until the hardware arrives.

This repository collects the four component projects in one place, each in its
own top-level directory with its full history, and holds the cross project
contracts and the whole system test.

## The four projects

| Project | What it is | Language | Version |
|---|---|---|---|
| [`stm32-bare-metal`](stm32-bare-metal) | STM32F407 board support package, no vendor HAL: startup, clocks, interrupts, DMA, UART, SPI, I2C, CAN, ADC, timers, watchdogs, RTC, flash, MPU, low power, plus Renode models | C | v0.9.6 |
| [`secure-bootloader`](secure-bootloader) | A/B secure bootloader: Ed25519 verification, anti rollback with an OTP floor, trial boot and automatic rollback, golden image recovery, UDS updates over CAN and UART | C | v0.2.4 |
| [`rtos-internals`](rtos-internals) | `tk`, a preemptive RTOS written from scratch (Cortex-M4F with a RISC-V port), and the FreeRTOS node firmware: sampling, CAN telemetry, UDS diagnostics, supervision, quiet mode, secure updates | C | v0.3.0 |
| [`linux-bsp-beaglebone`](linux-bsp-beaglebone) | The gateway: Buildroot, mainline U-Boot and Linux, signed FIT verified boot, RAUC A/B updates, an upstream style AS7341 IIO driver, SocketCAN, ISO-TP, the UDS update orchestrator, telemetry storage, mutual TLS and OTA | C, Linux | v0.9.1 |

Each project's tags are prefixed with its name (for example
`stm32-bare-metal/v0.9.6`, `secure-bootloader/v0.2.4`) so the release
histories stay distinct inside the one repository.

## How the parts fit together

```
  developer machine (signs firmware, holds the root keys)
            |
            v  signed image over mutual TLS or a local file
  +-------------------------------+
  |  BeagleBone Black gateway     |   linux-bsp-beaglebone
  |  gatewayd: telemetry + UDS    |
  +-------------------------------+
            |  CAN 500 kbit/s, ISO-TP, UDS (ISO 14229)
      +-----+-----+-----------------+
      v           v                 v
  +--------+  +--------+        +--------+
  | node 1 |  | node 2 |  ...   | node N |   STM32F407
  +--------+  +--------+        +--------+
  each node: secure-bootloader  ->  rtos-internals firmware  ->  stm32-bare-metal drivers
```

Dependency direction (each project consumes the one below it at a known good
version, never a live working tree):

```
  linux-bsp-beaglebone   vendors rtos-internals' CAN and UDS contracts and
                         secure-bootloader's image verifier (tools/sync-contracts.sh)
          |
  rtos-internals         consumes stm32-bare-metal and secure-bootloader
          |
  secure-bootloader      CMake FetchContent: stm32-bare-metal
          |
  stm32-bare-metal       the base, depends on nothing
```

The authoritative contracts are machine readable in the projects that own them:
`rtos-internals/contracts/can_ids.yaml` and `node.dbc` for the CAN and UDS
side, and `secure-bootloader/docs/image-format.md` for the image format.
[`CONTRACTS.md`](CONTRACTS.md) is a human readable summary.

## Status

Stage 1, build and verify in emulation, is complete. Every board test is
written and skipped as "pending hardware". Stage 2 is the bring up on real
STM32F407 and BeagleBone Black boards, which mostly means running the tests
that already exist. Each project's own README lists what is open.

The whole system ran end to end in emulation: the QEMU gateway, two Renode
nodes behind the real bootloader, a signed update over virtual CAN with trial
boot, confirm and commit, and a tampered or rogue key image refused. The M13e
system test passes five of five scenarios with two nodes.

## Clone

```sh
git clone git@github.com:Sameerakhatoon/Trusted-Sensor-Network.git
```

Everything is in the one repository; there is nothing further to fetch.

## Build

Each project builds on its own; see its README for the exact commands and
toolchains. The common host is WSL2 Ubuntu 24.04 with the Arm GNU Toolchain,
a RISC-V toolchain, Renode, QEMU, CMake, Ninja and Python 3. In short:

```sh
# nodes
( cd stm32-bare-metal  && cmake --preset host && cmake --build build/host && ctest --preset host )
( cd secure-bootloader && cmake --preset host-test && ctest --preset host-test )   # finds repo 1 as a sibling
( cd rtos-internals    && tools/ci/build.sh host )

# gateway
( cd linux-bsp-beaglebone && tools/pki/mk-fit-key.sh ~/.gw-keys/fit gw-fit \
      br2-external/board/common/fit/gw-fit-pubkey.dtsi \
   && tools/pki/mkca.sh ~/.gw-keys/pki \
   && tools/br-make.sh qemu_arm_gateway_defconfig )
```

## Whole system test

[`tools/system-test.sh`](tools/system-test.sh) runs the end to end M13e flow:
it loads virtual CAN, starts the Renode nodes from `rtos-internals`, boots the
QEMU gateway from `linux-bsp-beaglebone`, and runs the scenarios (telemetry, a
tampered image, a signed update, a rogue key image, a node reset). It needs the
gateway image built first and `vcan0` loaded; the script prints what is missing.

## Licence

Each project carries its own licence (MIT or Apache-2.0); see each one.
