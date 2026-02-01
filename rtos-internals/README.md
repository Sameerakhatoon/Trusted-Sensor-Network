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

```bash
tools/ci/build.sh host        # unit tests with sanitizers, tool tests, drift check
tools/ci/build.sh qemu-an386  # tk on QEMU mps2-an386
tools/ci/build.sh qemu-rv32   # tk on QEMU virt RISC-V
tools/ci/build.sh stm32f407   # board images, Renode tests
```

## Status

| Milestone | Emulator (Me) | Board (Mh) |
|---|---|---|
| M0 skeleton and CI | done | nothing to do |
| M1 context switch | in progress | pending hardware |
| M2 lazy FPU, BASEPRI | | pending hardware |
| M3 primitives, inheritance | host tests done | pending hardware |
| M4 stack protection, tickless | host tests done | pending hardware |
| M5 RISC-V port | | nothing to do |
| M6 to M13 product firmware | | pending hardware |

Licence: Apache-2.0. Third-party code: see `THIRD_PARTY.md`.
