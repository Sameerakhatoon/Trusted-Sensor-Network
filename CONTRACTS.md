# Cross repository contracts

The interfaces the four repositories share. The authoritative, machine readable
sources are `rtos-internals/contracts/can_ids.yaml` and `node.dbc`, and
`secure-bootloader/docs/image-format.md`; `linux-bsp-beaglebone` vendors copies
through `tools/sync-contracts.sh` at pinned commits. This file is the summary.

## Bus

- CAN 500 kbit/s, 11 bit identifiers.
- ISO-TP (ISO 15765-2) for UDS, padding byte `0xCC`, the node sets the flow
  control block size and STmin from its receive buffer.

## UDS addressing (ISO 14229)

- Node `i` (1 based): request id `0x7E0 + (i - 1)`, response id `0x7E8 + (i - 1)`.
- Gateway heartbeat: `0x010`, once a second.

## Diagnostic routines (service 0x31)

| Routine | Owner | Meaning |
|---|---|---|
| `0xFF00` | bootloader | erase the inactive slot |
| `0xFF01` | bootloader | check an image (signature, security counter, slot, hardware id) |
| `0xFF02` | application | quiet mode, bus wide; start takes a 2 byte timeout in seconds |

## Data identifiers (service 0x22)

| DID | Owner | Contents |
|---|---|---|
| `0xFD00` | bootloader | boot and slot state, 32 bytes, one layout everywhere; flags byte bit 6 is a pending confirm request |
| `0xFD01` | bootloader | boot share and measured boot log |
| `0xFD02` | bootloader | metadata and transport counters |
| `0xFD10` | bootloader | execution mode, 1 byte: `0x00` application, `0x01` bootloader |
| `0xFD20`..`0xFD22` | application | identity and status |
| `0xFD23` | application | crash record; layout 2 carries the full 548 byte record |
| `0xFD24`..`0xFD26` | application | sensor and telemetry data |

The application mirrors `0xFD00` to `0xFD02` and `0xFD10` with the bootloader
layouts, so a tester can always ask which server answers.

## Update flow

1. Gateway downloads a signed image into the inactive slot (UDS 0x34/0x36/0x37).
2. Routine `0xFF01` verifies and marks the slot pending.
3. The gateway resets the node (`11 01`); the bootloader trial boots the new slot.
4. The application health check passes, then asks to confirm; the next boot
   commits. Until that boot `0xFD00` reports the slot as trial by design.
5. A failed check, a bad signature or a rogue key leaves the node on its
   confirmed slot.

## Flash and RAM (STM32F407, 1 MB flash, RM0090)

| Region | Use |
|---|---|
| S0..S1 | bootloader |
| S2..S3 | boot state and the CONFIG record |
| S4 | crash and log ring (keeps the newest 8 records when full) |
| slot A `0x08020000`, slot B `0x08080000` | the two application images |
| S11 | golden image |

- Boot share at `0x2001F800`: the bootloader hands the decoded reset cause
  (repo 1's `bm_reset_cause_t` values) and the raw RCC_CSR flags to the app.
- RTC backup: `BKP0R` = "PROG" magic (`0x50524F47`) requests recovery;
  `BKP1R` is the failed boot counter (the bootloader increments it on each
  jump to an app, the app writes 0 once healthy, at 5 the bootloader recovers);
  `BKP8R`, `BKP9R` belong to repo 1.

## Image format

- 512 byte header, Ed25519 signature (Monocypher), a monotonic security counter
  for anti rollback with an OTP floor.
- Two builds per release, one linked for slot A and one for slot B; the gateway
  sends the build for the inactive slot and `0xFF01` rejects a mismatch.

## Keys

- One root key signs image keys; image keys sign images. The root public key
  table is linked into the bootloader and the application (`tsn::root_keys`).
- The gateway's uplink uses mutual TLS with its own PKI, separate from the
  firmware signing keys.
