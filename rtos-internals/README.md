# rtos-internals

Repo 3 of the trusted sensor network: the application layer of an
STM32F407G-DISC1 sensor node on a 500 kbit/s CAN bus to a BeagleBone Black
gateway.

- **Part A, `tk`:** a small preemptive kernel written from the ARMv7-M
 Architecture Reference Manual for the Cortex-M4F, ported to RISC-V (RV32IMAC
 on QEMU `virt`) by replacing only the port layer.
- **Part B:** the node's product firmware on FreeRTOS V11.1.0: sampling,
 CAN telemetry, ISO-TP and UDS, the A/B update agent, supervision, logging,
 fault capture and tickless Stop mode.
- **Part C:** the timing analysis: trace pins, DWT cycle counts,
 response-time analysis and injected overruns.

Built for the STM32F407 and verified in QEMU, Renode and host tests;
hardware verification is pending (stage 1 of the emulator-first plan).

## The CAN contract (for repo 4)

| File | What |
|---|---|
| `app/config/can_ids.yaml` | the single source of truth |
| `docs/can/can-contract.md` | generated ID table and layouts |
| `docs/can/node.dbc` | generated DBC, 49 messages (heartbeat plus 6 frames x 8 nodes) |
| `tools/candefs/node_defs.py` | generated, standard-library-only Python module with golden vectors |
| `docs/can/uds-application.md` | UDS services, update sequence and DID layouts |

## Build

The Python packages (generators, pytest suites, the signing step) are in
`requirements.txt`. CMake uses `~/embedded/.venv` when it exists and
otherwise `python3` on the PATH, as CI does:

```bash
git submodule update --init
python3 -m venv ~/embedded/.venv && ~/embedded/.venv/bin/pip install -r requirements.txt
tools/ci/build.sh host        # unit tests with sanitizers, tool tests, drift check
tools/ci/build.sh qemu-an386  # tk on QEMU mps2-an386
tools/ci/build.sh qemu-rv32   # tk on QEMU virt RISC-V
tools/ci/build.sh stm32f407   # board images, Renode tests
```

## Status

Stage 1 of the emulator-first plan: built for the STM32F407, verified on the
host, QEMU and Renode; hardware verification pending.

| Milestone | Emulator (Me) | Board (Mh) |
|---|---|---|
| M0 skeleton and CI | done | nothing to do |
| M1 context switch | done: T-QEMU-01, 03, T-HOST-01, 02, tk_blinky in Renode | pending hardware |
| M2 lazy FPU, BASEPRI | done: T-QEMU-02, 05, 06 | pending hardware |
| M3 primitives, inheritance | done: T-HOST-03 to 08, T-QEMU-04, 09 | pending hardware |
| M4 stack protection, tickless | done: T-QEMU-07, 08, 10, T-HOST-09, 22 | pending hardware |
| M5 RISC-V port | done: T-RV-01 to 06 | nothing to do |
| M6 product skeleton | done: T-RENODE-01, T-SA-03, T-SA-06, FW-OS-02 check | pending hardware |
| M7 sampling and telemetry | done: T-HOST-14 to 16, contract and DBC (v0.1.0); sensors interim polled | pending hardware |
| M8 ISO-TP and UDS | done: T-HOST-11, 12, T-RENODE-02, T-FI-10 (1,000,000 cases) | pending hardware |
| M9 update agent | done: T-HOST-13, 19; T-RENODE-03 (signed download, trial boot, confirm and commit through repo 2's bootloader) | pending hardware |
| M10 supervision, log, faults | done: T-HOST-17, 18, 21, T-RENODE-04, T-RENODE-05 (RTOS context in repo 1's crash records) | pending hardware |
| M11 low power | done: T-HOST-23 (decision and battery estimate); Stop and RTC wake exercised in Renode (test_m11_tickless_sleep_and_stop_with_rtc_wake) | pending hardware |
| M12 timing analysis | model and gate (T-SA-05) on estimated budgets; T-FI-01, 02 detection in Renode | pending hardware |
| M13 integration | done: whole-system emulation on vcan (two nodes behind the bootloader, signed update, node reset mid-run); M13e scenario 05's full download over vcan is an emulation limit (E14), covered in virtual time and pending hardware | pending hardware |

36 hardware tests are written and skipped as pending hardware (`tests/hil`).
Coverage of the kernel core and protocol services: 96 percent of lines.

Licence: Apache-2.0. Third-party code: see `THIRD_PARTY.md`.
