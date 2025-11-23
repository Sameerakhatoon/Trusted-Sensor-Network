# secure-bootloader

The immutable first stage of a trusted sensor network node: an STM32F407 (Cortex-M4) bootloader
that verifies an Ed25519 certificate chain over every image on every boot, boots one of two
execute-in-place slots, runs new images as a trial with automatic rollback, keeps its state in a
power-safe log, and accepts updates through one UDS server over CAN (ISO-TP) and a COBS-framed UART.

It is repo 2 of four: [stm32-bare-metal](../stm32-bare-metal) (drivers and startup),
**secure-bootloader** (this repo), [rtos-internals](../rtos-internals) (the FreeRTOS application,
which links `lib/bootstate`) and [linux-bsp-beaglebone](../linux-bsp-beaglebone) (the gateway,
which verifies TSN1 images and drives the UDS update).

**Status:** built for the board, verified on the host and in Renode; hardware verification pending.

| Milestone | Emulator / host | Board |
|---|---|---|
| M0 skeleton, CI, threat model, ADRs | done | n/a |
| M1 host core libraries, FI-01, fuzzing | done | n/a |
| M2 tsnsign and shared vectors | done | n/a |
| M3 first verified boot | in progress | pending hardware |
| M4 to M12 | planned | pending hardware |

## What is in it

| Path | What |
|---|---|
| `lib/bootstate` | power-safe boot state store (S2/S3) with the CONFIG record; shared with repo 3 |
| `lib/image` | TSN1 header and TLV parser, certificate chain verifier, reason codes |
| `lib/crypto` | SHA-256 from FIPS 180-4, the Ed25519 wrapper over Monocypher 4.0.2 |
| `lib/transport` | CRC-32 (zlib), COBS, ISO-TP |
| `lib/uds` | table-driven UDS server and the bootloader's programming services |
| `lib/fih` | fault-injection hardening helpers |
| `boot/` | boot decision state machine, boot core, handoff, measured boot |
| `tools/tsnsign` | Python signing tool: keygen, cert, sign, verify, inspect, bundle, PKCS#11 |
| `keys/dev` | the DEV-INSECURE key hierarchy, public on purpose, refused by production builds |
| `test/` | Unity unit tests, FI-01 power-cut campaign, libFuzzer targets, pytest, shared vectors |
| `docs/` | threat model, ADRs, image format, UDS contract, requirements and traceability |

## Contracts for the other repos

- [docs/image-format.md](docs/image-format.md): the TSN1 format, the verification algorithm, the
  linker contract, the boot state and CONFIG records, the boot share.
- [docs/uds-contract.md](docs/uds-contract.md): addressing, timing, every service and NRC, the DIDs,
  the update sequence.
- `lib/bootstate/bootstate.h`: `bs_init`, `bs_read`, `bs_mark_empty`, `bs_mark_pending` (the trial
  request), `bs_confirm_current`, `bs_get_config`, `bs_node_index`, `bs_set_node_number`.
- `tools/tsnsign`: `tsnsign verify` is the reference for the gateway's own check; `fmt.py` can be
  imported.

Consume `lib/` from CMake with `add_subdirectory(<this repo>/lib)` and link `tsn::bootstate` or
`tsn::image`; pin a tag (`v0.1.0` or later).

## Quick start

```bash
python3 -m venv .venv && .venv/bin/pip install cryptography pynacl click pyelftools pytest hypothesis ruff mypy
```

```bash
scripts/host-test.sh
```

```bash
scripts/py-test.sh
```

```bash
scripts/fi01.sh 1000
```

```bash
scripts/fuzz.sh 60
```

Signing an image for slot B with the dev keys:

```bash
PYTHONPATH=tools/tsnsign python3 -m tsnsign sign --key keys/dev/dev-image-k1.pem --cert keys/dev/dev-image-k1.kcrt --slot B --version 1.4.0+27 --counter 5 --in app_B.elf --out app_B.tsn
```

## Safety warnings

- **RDP Level 2 is irreversible** (RM0090 s3.7.3): the chip can never be debugged again and its
  option bytes are frozen. It is applied only to a dedicated burn board at milestone M12.
  See [docs/dev-policy-rdp.md](docs/dev-policy-rdp.md).
- **OTP cannot be erased.** The development board never writes OTP except the ledger-tracked test
  block 15 in HIL-17. Dev builds contain no OTP write code at all.
- **WRP blocks mass erase.** Clear write protection before any RDP regression or mass erase.
- The keys in `keys/dev` are public. Never ship an image signed with them; production builds
  refuse them.

## Licence

Apache-2.0 for first-party code. Monocypher 4.0.2 is CC0 or BSD-2-Clause (third_party/monocypher).
Unity and fff are MIT.
