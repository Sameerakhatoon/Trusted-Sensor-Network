# UDS application contract (node application side)

Owner: repo 3. Consumer: repo 4 (gatewayd tester). The bootloader side of the
same services belongs to repo 2 and uses the same CAN IDs, so the tester never
changes addressing after an ECUReset. IDs and constants are generated into
`app/generated/can_ids.h` and `tools/candefs/node_defs.py` (`UDS` dict) from
`app/config/can_ids.yaml`. This page fixes the byte layouts that the YAML does
not express.

Contract version 1, published with tag `v0.1.0`.

## Transport

| Item | Value |
|---|---|
| Physical request / response | 0x7E0 + i / 0x7E8 + i, i = node number - 1 |
| Functional request | 0x7DF, single frames only, accepted for 0x3E and 0x10 0x01 |
| ISO-TP | ISO 15765-2 normal addressing, padding 0xCC, max 4095 bytes |
| Node as receiver | flow control BS = 8, STmin = 1 ms; N_Cr = 1000 ms |
| Node as sender | honours the tester's BS and STmin; N_Bs = 1000 ms |
| P2server / P2*server | 50 ms / 5000 ms (in the 0x50 positive response) |
| S3server | 5000 ms; any request or 0x3E resets it |

### Why BS = 8 and STmin = 1 ms

A received frame passes three buffers on its way to the ISO-TP layer, and a
sender that honours the node's flow control must never overfill any of them:

1. **bxCAN's receive FIFO, 3 frames.** The CAN1 RX interrupt (level 6) moves
   each frame into repo 1's ring. A frame is lost (FOVR) only if the
   interrupt is delayed while 3 more frames arrive. With STmin = 1 ms the
   sender leaves at least 1 ms between consecutive frames (an 8-byte frame
   takes about 0.25 ms on the bus at 500 kbit/s), so the interrupt may be up
   to about 3 ms late. What can delay it is short: FreeRTOS critical sections
   (BASEPRI 0x50, tens of microseconds), the CAN status interrupt (level 4,
   flags only) and the I2C interrupt (level 5, a byte at a time). A flash
   erase or program stalls the CPU for longer, but only while the node is
   working on a request, when the sender is waiting for its response and sends
   nothing.
2. **Repo 1's ring, 64 frames.** `isotp_rx` runs at the highest application
   priority, is woken by the ring's hook and empties it in one go. BS = 8 bounds
   the frames in flight between two flow controls, so the ring holds at most
   8 consecutive frames plus whatever other traffic passes the filters (the
   gateway heartbeat and functional requests).
3. **The ISO-TP reassembly buffer, 4095 bytes,** sized for the longest
   request (TransferData: 2050 bytes).

A larger STmin would only slow downloads on the board. Frames lost before the
node sees them are counted: event CAN_RX_LOSS gives the totals of FIFO
overruns and ring drops whenever they change. Under the Renode vcan launcher
the node lost received frames until repo 1 modelled the SYSCFG EXTI
multiplexer (E13 in `docs/emulator-vs-hardware.md`); since then 2050-byte
requests pass at 1 ms between consecutive frames.

## Services

| SID | Sub-functions or form | Sessions | Notes |
|---|---|---|---|
| 0x10 | 0x01 default, 0x02 programming, 0x03 extended | all | 0x02 refused with NRC 0x22 while the running image is in trial and unconfirmed |
| 0x11 | 0x01 hard reset, 0x60 reset into bootloader recovery | all | positive response is on the bus before the reset |
| 0x22 | one or more DIDs per request | all | NRC 0x31 unknown DID, 0x13 odd length |
| 0x27 | seed and key | build option | the image signature is the security control, not 0x27 |
| 0x31 | 0x01 start: RID 0xFF00, 0xFF01; RID 0xF0F0 debug only | programming (0xF0F0 extended) | |
| 0x34 | ALFID 0x44, address = inactive slot start, size <= 384 KB | programming | response maxNumberOfBlockLength 0x0802 |
| 0x36 | block sequence counter from 0x01, wraps 0xFF -> 0x00 | programming | a repeated last block is acknowledged without reprogramming; NRC 0x73 otherwise |
| 0x37 | none | programming | NRC 0x24 unless all announced bytes arrived |
| 0x3E | 0x00, 0x80 (suppress positive response) | all | |

Negative responses: 0x11 service not supported, 0x12 sub-function not
supported, 0x13 length, 0x22 conditions not correct, 0x24 sequence, 0x31 out of
range, 0x72 programming failure, 0x73 wrong block sequence counter, 0x78
response pending (sent before each sector erase and then at least every 2 s),
0x7F not supported in the active session. For functional requests, NRCs 0x11,
0x12 and 0x31 are suppressed.

## Update sequence the tester must follow

1. `10 02` (programming session), keep the session alive with `3E 80`.
2. Read `22 FD00`, pick the build linked for the inactive slot.
3. `31 01 FF00` erase the inactive slot. Expect one `7F 31 78` per 128 KB
   sector; each sector stalls the node's CPU for 1 to 2 s and telemetry stops
   meanwhile (ADR-005).
4. `34 00 44 <addr u32 BE> <size u32 BE>`, answer `74 20 08 02`.
5. `36 <bsc> <up to 2048 bytes>` until done, then `37`.
6. `31 01 FF01` check: signature, security counter, slot, hardware ID. Status
   byte 0x00 means pass; the node then requests a trial boot.
7. `11 01`. The bootloader trial-boots the new slot; the application confirms
   within 120 s after its health checks, otherwise the bootloader rolls back.

## DID layouts

All multi-byte fields are little-endian, matching the CAN frames, except
where a field is inherited from repo 2 (0xFD00 to 0xFD02 use repo 2's layouts
unchanged). Lengths are maximums for the variable DIDs.

### 0xF180, 0xF186, 0xF18C, 0xF189, 0xF191 (identification)

- 0xF180 (16): bootloader version string from repo 2, NUL padded.
- 0xF186 (1): active session 0x01, 0x02 or 0x03.
- 0xF18C (12): the STM32F407 96-bit unique ID, bytes in address order from
  0x1FFF7A10.
- 0xF189 (8): major, minor, patch, build (u8 each), then the first 4 bytes of
  the git commit hash.
- 0xF191 (4): board revision letter (ASCII), accelerometer WHO_AM_I (0x3F
  LIS3DSH, 0x3B LIS302DL, 0x00 absent), BME280 chip ID (0x60, or 0x58 for a
  BMP280), reserved 0.

### 0xFD00, 0xFD01, 0xFD02, 0xFD10 (the bootloader's DIDs, mirrored)

The application answers the bootloader's diagnostic DIDs with repo 2's
layouts (its `docs/uds-contract.md`; shared contract 00-index.md, resolved
conflict 1), so a tester uses one parser whichever side answers. Multi-byte
fields here are big-endian, as in repo 2.

- 0xFD10 (1): execution mode, `0x00` in the application. The bootloader
  answers `0x01` in recovery and `0x02` in programming, so `22 FD10` tells a
  tester which side it is talking to.
- 0xFD00 (32): boot state from `bs_read()` (layout in repo 2's contract);
  byte 0 mode is `0x00`, byte 2 the slot the application runs from.
- 0xFD01 (200): the first 200 bytes of the boot share at `0x2001F800`, or
  zeros when no valid share is present (no bootloader ran).
- 0xFD02 (32): eight u32: boot-state record sequence, records written since
  reset, erase counts of S2 and S3, ISO-TP receive overflows, COBS discards
  (always 0 in the application, which takes no COBS input), CAN bus-off
  count, duration of the last image check in us (RID 0xFF01 since this
  reset, 0 if none).

### 0xFD20 task timing (up to 2 + 16 x 24 = 386 bytes)

Header: u8 layout version (1), u8 task count N. Then N records of 16 bytes:

| Offset | Type | Field |
|---|---|---|
| 0 | u8 | trace ID (the task's ID on the trace pins and in the event log) |
| 1 | u8 | FreeRTOS priority |
| 2 | u16 | period or minimum inter-arrival time T, ms |
| 4 | u16 | relative deadline D, ms |
| 6 | u32 | maximum observed response time, us |
| 10 | u32 | maximum observed execution time per job, us |
| 14 | u8 | deadline misses (saturating 255) |
| 15 | u8 | overruns (saturating 255) |

Task names for each trace ID are in `app/config/taskset.yaml`.

### 0xFD21 stack report (up to 2 + 8 x 24 + 4 = 198 bytes)

Header: u8 version (1), u8 N. N records of 8 bytes: u8 trace ID, u8 margin
percent (free / size at the high-water mark), u16 stack size in words, u16
minimum free words ever, u16 budget in words. Trailer: u16 MSP size in words,
u16 MSP minimum free words.

### 0xFD22 event log tail (up to 4 + 16 x 127 = 2036 bytes)

Header: u8 version (1), u8 record count, u16 records dropped since boot.
Then the newest records, oldest first, 16 bytes each, in the format of
FW-LOG-01: u32 timestamp ms, u16 event ID (`app/config/events.yaml`), u8
level, u8 task trace ID, u32 arg0, u32 arg1. Decode with `tools/logdec/logdec.py`.

### 0xFD23 last crash record (up to 548 bytes, layout version 2)

u8 version (2), u8 flags (bit 0 valid, bit 1 already read once), u16 length L
(little-endian) of repo 1's record, then L bytes of repo 1's crash record
(`bm_crash_record_v1`, all 416 bytes: reason, core and fault status registers,
the assert fields, the fault hook's RTOS context, 64 words of stack), then the
128-byte RTOS extension (FW-FLT-02); 548 bytes in all, carried by ISO-TP like
any long DID. Decoded by `tools/crash/crashdec.py`. Always answered: with no
valid record (repo 1's backup SRAM record without its magic) the answer is
`02 <flags> 00 00` and nothing more. Bit 1 is set once the DID has been read
in this boot.

Layout 1 (version byte 1, before the limit was raised from 256 bytes) carried
only the record's first 124 bytes; a reader tells them apart by the version
byte, and `crashdec.py` reads both.

### 0xFD24 power statistics (32 bytes)

Eight u32: milliseconds in Run, Sleep, Stop; Stop entries; aborted Stop
entries; wakes by RTC; wakes by other sources; reserved.

### 0xFD25 live sensors (24 bytes)

| Offset | Type | Field |
|---|---|---|
| 0 | i16 x 3 | filtered acceleration x, y, z, mg |
| 6 | u16 | vibration RMS, 0.1 mg |
| 8 | u16 | vibration peak, mg |
| 10 | i16 | temperature, 0.01 C |
| 12 | u16 | humidity, 0.01 %RH |
| 14 | u32 | pressure, Pa |
| 18 | u8 | flags: bit 0 acc degraded, bit 1 env degraded, bit 2 env stale |
| 19 | u8 | accelerometer WHO_AM_I |
| 20 | u8 x 4 | reserved, 0 |

"Not available" uses all ones in the field, as on the bus.

### 0xFD26 reset-cause history (16 bytes)

Eight 2-byte entries, newest first: u8 reset cause (the `reset_cause` enum of
NODE_STATUS), u8 uptime before that reset in units of 10 minutes (254 means
254 or more, 255 unknown). Unused entries are 0xFF 0xFF.

## Routines

- 0xFF00 erase the inactive slot: status record `71 01 FF00` after the last
  sector; NRC 0x78 before each sector.
- 0xFF01 check programming dependencies: NRC 0x78 first (the check runs past
  P2), then `71 01 FF01 <status>`; status 0x00 pass, 0x01 signature, 0x02
  security counter, 0x03 wrong slot or load address, 0x04 hardware ID, 0x05
  digest, 0x06 bootloader library version mismatch.
- 0xFF02 quiet mode (FW-PWR-05, extended session, application only; shared
  contract 00-index.md):
  - `31 01 FF02 <timeout s, u16 BE>` start, 0 meaning until woken: answers
    `71 01 FF02 00`, then the node sends NODE_STATUS with node_state 8 QUIET,
    pauses sampling and sleeps in Stop. It wakes on a CAN frame (that first
    frame is lost: it only wakes the core), motion on the accelerometer, console
    input or the timeout, resumes sampling and sends NODE_STATUS with its
    previous state at once. Kernel time (and the uptime in NODE_STATUS) does
    not advance while it sleeps; the RTC does.
  - `31 02 FF02` stop: cancels a start not entered yet; `71 02 FF02 <state>`.
  - `31 03 FF02` results: `71 03 FF02 <state> <last wake> <last quiet s, u16
    BE>`; state 0 awake, 1 start pending; last wake 0 none, 1 CAN, 2 motion,
    3 timeout, 4 console, 5 Stop could not be entered.
  - A tester talking to a quiet node sends one frame to wake it, waits for
    NODE_STATUS (about 10 ms on the board), then talks normally.
  - Quiet mode is bus-wide. In Stop the CAN controller has no clock; what
    wakes the core is the falling edge of a frame's start bit on the RX pin
    through EXTI 0, before any identifier has been received. So any frame from
    any sender wakes the node, and it cannot wake only for its own IDs. The
    gateway quiets every node and pauses its own heartbeat (0x010, which would
    otherwise wake every node each second), and resumes it to wake them.
    Quieting a single node on a busy bus is allowed but pointless: the next
    frame wakes it.
  - Whatever woke it (CAN, motion, console or the timeout), the node stays
    awake, sends NODE_STATUS at once and does not try to judge the waking
    frame. Nothing in the node faults on a missing heartbeat: the heartbeat is
    only needed once to confirm a trial image, and kernel time (with the 120 s
    trial window) does not advance while the node is quiet.
- 0xF0F0 fault injection (debug builds, extended session): `31 01 F0F0 <op>
  <task index in taskset.yaml order> <u32 BE argument>`; op 0x01 inflate job time by argument us,
  0x02 stop check-ins, 0x03 clear injections.
