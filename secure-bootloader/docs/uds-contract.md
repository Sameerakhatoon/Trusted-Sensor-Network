# UDS contract (bootloader side)

Normative, contract version 1. Repo 4's tester and repo 3's application-side UDS server implement
against this document. ISO 14229-1 is a paid standard: byte layouts follow the publicly documented
service formats (python-udsoncan documentation and the uds knowledge base) and are to be checked
against the standard text if it is obtained. UDS payloads are big-endian. The reference
implementation is `lib/uds` (server) and `tools/tsn-tester` (client).

## 1. Transport and addressing

| Parameter | Value |
|---|---|
| Bus | classic CAN 2.0B, 500 kbit/s, 11-bit IDs (node BTR `0x001A0005`: BRP 6, 1 + 11 + 2 tq, sample point 85.7 %) |
| Physical request ID | `0x7E0 + i` |
| Physical response ID | `0x7E8 + i` |
| Functional request ID | `0x7DF` (only 0x10, 0x11 and 0x3E with suppressPosRsp are acted on) |
| Node index i | node number (1 to 8, CONFIG record) minus 1; 0 if the record is absent |
| ISO-TP | ISO 15765-2 normal addressing; DLC 8, padding byte `0xCC` in both directions; received single frames with a shorter DLC accepted |
| Node flow control | BS 0, STmin 0; the node honours the tester's BS and STmin when it sends |
| ISO-TP timeouts | N_Bs 1,000 ms, N_Cr 1,000 ms; a sequence-number error aborts reception |
| Max PDU | 1,100 bytes received; a First Frame announcing more gets FC with FS = 2 (overflow) |
| UART link | USART2 115200 8N1; frame = `0x00`, `COBS(type || data || CRC32_LE(type || data))`, `0x00` (receivers ignore empty frames); type 1 UDS PDU, 2 log line, 3 recovery banner; decoded frames over 1,040 bytes, bad COBS or a bad CRC are dropped and counted |

Linux testers: set `CAN_ISOTP_TX_PADDING` with `0xCC` on the can-isotp socket (and optionally
`CAN_ISOTP_CHK_PAD_LEN`). Repo 3 reserves `0x7DF`, `0x7E0` to `0x7E7` and `0x7E8` to `0x7EF`.

## 2. Timing

| Parameter | Value |
|---|---|
| P2server_max | 50 ms |
| P2*server_max | 5,000 ms |
| Response pending | the node sends `7F <SID> 78` before any operation that may exceed 50 ms (every sector erase, verification), and repeats it at least every 2,000 ms |
| S3server | 5,000 ms in the programming session; on expiry any transfer is aborted (the slot stays EMPTY) and the session returns to default. The tester sends `3E 80` every 2,000 ms when idle |

A 128 KB sector erase stalls the CPU for 1 to 2 s on the F407 (single bank): the 0x78 is sent
before each sector, the node is deaf during it, and the tester must wait for the response.

## 3. Services

Positive response: request SID + 0x40. Negative: `7F <SID> <NRC>`. Every request is length-checked
before any field is read (NRC 0x13). Any SID not listed: NRC 0x11.

| Service | Request | Positive response | NRCs |
|---|---|---|---|
| DiagnosticSessionControl | `10 01` default, `10 02` programming, `10 03` extended | `50 xx 00 32 01 F4` (P2 = 50 ms, P2* = 500 x 10 ms) | 0x12, 0x13, 0x22 (programming refused while a protection mismatch is unresolved in production) |
| ECUReset | `11 01` | `51 01`, then reset after the transmit completes (at most 10 ms) | 0x12, 0x13 |
| ReadDataByIdentifier | `22 <DID:2>` (one DID per request) | `62 <DID:2> <data>` | 0x13, 0x31 unknown DID |
| SecurityAccess (build option) | `27 01`; `27 02 <176-byte key>` | `67 01 <16-byte seed>`; `67 02` | 0x12, 0x13, 0x24, 0x35, 0x36 (3 attempts), 0x37 (10 s delay) |
| RoutineControl eraseMemory | `31 01 FF 00 44 <addr:4> <size:4>` | one or more `7F 31 78`, then `71 01 FF 00 00` | 0x13, 0x22, 0x31 bad region, 0x33, 0x72 erase failed, 0x93 |
| RoutineControl checkProgrammingDependencies | `31 01 FF 01` | `7F 31 78`, then `71 01 FF 01 <reason:1>` (0x00 valid, slot now PENDING) | 0x24 no completed transfer, 0x7F wrong session |
| RequestDownload | `34 00 44 <addr:4> <size:4>` | `74 20 04 02` (maxNumberOfBlockLength 1,026, counting SID and counter) | 0x13, 0x22 slot not erased in this session, 0x31 bad address or size, 0x33, 0x70 target is the only valid slot |
| TransferData | `36 <bsc> <up to 1,024 bytes>` | `76 <bsc>` | 0x13, 0x24 no download active, 0x71 exceeds the announced size, 0x72 program or read-back failure, 0x73 wrong counter, 0x93 |
| RequestTransferExit | `37` | `77 <crc32:4>` (zlib CRC-32, big-endian, of every byte received) | 0x13, 0x24 |
| TesterPresent | `3E 00` or `3E 80` | `7E 00` (none for 0x80) | 0x12, 0x13 |

Rules:
- Sessions: 0x31, 0x34, 0x36, 0x37 only in the programming session (NRC 0x7F otherwise, or 0x31
  for an unknown routine).
- eraseMemory and RequestDownload target exactly a slot: address = slot base, size = slot size
  for erase; size at most the slot size for download. The golden slot needs SecurityAccess when
  that option is built in, and a GOLDEN-usage certificate (checked at 0xFF01).
- eraseMemory refuses (0x22) the active CONFIRMED slot unless the other slot holds a verified
  CONFIRMED image; then the active slot moves to the other one first.
- TransferData: first block counter 0x01, wrapping 0xFF to 0x00; a repeat of the previous counter
  is acknowledged again without programming; any other counter is 0x73.
- Before any erase or program the node checks VDD (VREFINT) and refuses with 0x93 below 2.8 V.
- With `TSN_SECURITY_ACCESS=ON`, routine 0xFF00 and service 0x34 also need level 0x01 unlocked
  (0x33). The key is the tester's DIAG certificate (112 bytes) followed by an Ed25519 signature by
  that key over `"TSN1-SA" || UID (12 bytes) || seed (16 bytes)`.

## 4. Data identifiers

| DID | Name | Length | Content (big-endian) |
|---|---|---|---|
| `0xF180` | bootSoftwareIdentification | 16 | ASCII, for example `TSNBL 0.1.0`, zero padded |
| `0xF181` | applicationSoftwareIdentification | 4 | packed semver of the active image, `0xFFFFFFFF` if none |
| `0xF186` | activeDiagnosticSession | 1 | 0x01, 0x02 or 0x03 |
| `0xF18C` | ECUSerialNumber | 24 | UID as 24 ASCII hex characters |
| `0xF191` | hardware number | 8 | board ID (2), board revision (2), flash KB (2), MCU device ID `0x0413` (2) |
| `0xFD00` | boot state | 32 | below |
| `0xFD01` | measured boot log | 200 | the first 200 bytes of the boot share (docs/image-format.md section 8) |
| `0xFD02` | counters and health | 32 | metadata seq (4), metadata writes since reset (4), erase counts S2 and S3 (4 + 4), ISO-TP overruns (4), COBS discards (4), bus-off count (4), last verify time in us (4) |
| `0xFD10` | execution mode | 1 | 0x00 application, 0x01 bootloader recovery, 0x02 bootloader programming |

DID 0xFD00 (32 bytes): 0 mode (as 0xFD10); 1 active slot; 2 running slot; 3 to 5 state of A, B,
golden (EMPTY `0xFF`, PENDING `0x5A`, TRIAL `0x3C`, CONFIRMED `0xA5`, BAD `0x00`); 6 trial attempts;
7 last reason; 8 to 11 version A; 12 to 15 version B; 16 to 19 version golden; 20 to 23 application
security floor; 24 to 25 key serial floor; 26 root revoked mask; 27 flags (bit 0 OTP tamper, bit 1
production, bit 2 RDP at least level 1, bit 3 WRP as expected, bit 4 protection mismatch, bit 5
trial in progress, bit 6 confirm requested); 28 to 31 metadata sequence number. A slot that has
asked to be confirmed still reads TRIAL here until the next boot, because only the bootloader
commits (section 5).

Bit 6 (since v0.2.1) is set while the running TRIAL slot has a pending confirm request
(`BS_FLAG_CONFIRM_REQ` in the store) and is cleared by the commit at the next boot. It comes from the
store, not from the caller: `bs_fd00_flags()` in `lib/bootstate` computes it from any `bs_state_t`,
and `uds_did_fd00_encode()` ORs it into byte 27, so the bootloader and the application report the
same value.

The application answers 0xFD00 to 0xFD02 with the same layouts from `bs_read()`, so the tester has
one parser. `lib/uds/uds_did.c` has `uds_did_fd00_encode()` for repo 3 to reuse; an application that
builds byte 27 itself must OR in `bs_fd00_flags(&st)`.

## 5. Normal update (tester view)

```
 1  22 FD10                     where am I?
 2  22 FD00                     active slot, versions, floors
 3  pick the bundle image for the inactive slot; verify it locally (tsnsign verify algorithm)
 4  10 03                       extended session (application)
 5  10 02                       programming session
        a) the application implements steps 7 to 11 itself, or
        b) it answers 7F 10 78, writes RTC_BKP0R = "PROG" (0x50524F47) and resets; the
           bootloader then answers 50 02 00 32 01 F4 from its own programming session
 6  [27 01 / 27 02]             only with SecurityAccess built in
 7  31 01 FF 00 44 <slot base> <slot size>    7F 31 78 ... 71 01 FF 00 00
 8  34 00 44 <slot base> <image size>         74 20 04 02
 9  36 01 <1,024 bytes> ... 36 nn <rest>      76 nn each (counter wraps FF -> 00)
10  37                          77 <crc32>; compare with your own CRC-32
11  31 01 FF 01                 7F 31 78, then 71 01 FF 01 00 (valid, PENDING)
12  11 01                       51 01; node resets into TRIAL, running the new image
13  wait for the confirm request, for up to trial_deadline + 30 s (the application called
        bs_confirm_current()): poll 22 FD00 every 2 s until byte 27 bit 6 is set, the slot
        still reading TRIAL by design (see below); NODE_STATUS (CAN 0x200 + n) with
        trial_boot = 1 and confirmed = 1 is a second signal for the same event
        state BAD and a reason in 22 FD00 (the trial was rolled back)   failure
14  11 01                       51 01; the node resets and the bootloader commits at boot
15  22 FD00 after the reboot:
        state CONFIRMED and active = new slot   success
```

Nothing commits without a reset. `bs_confirm_current()` only writes a record with the confirm
request flag; the bootloader turns it into CONFIRMED, moves the active slot and raises the floors at
the next boot (image-format.md section 7). A tester that polls 22 FD00 for CONFIRMED without sending
the second `11 01` waits forever. Wait for 0xFD00 byte 27 bit 6 (or NODE_STATUS) and then reset.
Before v0.2.1, 0xFD00 had no such bit and NODE_STATUS was the only signal; a tester that must work
with older bootloaders and applications should accept either.

Recovery (no bootable image, button held, "PROG" magic, 5 failed boots): the node is already in the
bootloader, announces itself with a UART banner and answers `22 FD10` = 0x01. Start at step 5;
both slots may be targeted. An interrupted transfer has no resume in version 1: restart at step 7.

The banner is `TSNBL <version> UID=<24 hex> MODE=1 REASON=<one digit>`: 1 button held, 2 "PROG"
magic in RTC_BKP0R, 3 consecutive-failure counter (RTC_BKP1R) at 5, the application never wrote its
boot OK mark (image-format.md section 8), 4 boot-catch request (`10 02` within 200 ms of reset,
development builds), 5 no bootable image. In recovery, 0xFD00 byte 7 is the store's last reason if
it is non-zero, otherwise this recovery reason.

The recovery server starts in the default session, and a reset always returns it there. Routine
control (0x31), RequestDownload (0x34), TransferData (0x36) and RequestTransferExit (0x37) answer
NRC 0x7F (serviceNotSupportedInActiveSession) until `10 02`; the session check comes before the
sequence check. So a tester that continues a download with `36` after the node reset gets
`7F 36 7F`, not `7F 36 24`: send `10 02` and restart at step 7.
