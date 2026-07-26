# UDS tester: node firmware updates over ISO-TP

gatewayd is the UDS tester (ISO 14229-1) for the STM32F407 nodes. This
document describes the tester as implemented in `gatewayd/src/updater.c`,
`uds_client.c`, `imgverify.c` and `isotp_port.c`, and the contracts it
follows: repo 2's bootloader server (repo 2 spec section 6.13) and repo 3's
application server (`gatewayd/third_party/node-contract/uds-application.md`,
vendored at the commit in `third_party/PINNED`). It answers spec section
6.10 (GW-IMG-01 to GW-IMG-06, GW-UDS-01 to GW-UDS-12).

Status: the tester runs against a scripted fake node on a fake clock in the
host tests (`gatewayd/tests/test_updater.c`, 47 tests, passing under ASan and
UBSan). The QEMU tests against `tools/node_sim.py` (T-QEMU-09, T-QEMU-10) are
written. The whole-system run (`test/system`) updated repo 3's
node behind repo 2's real bootloader in Renode end to end: download, check,
trial, confirm request, commit reset, CONFIRMED. Nothing has been sent to a
real node (T-HIL-14, pending hardware). Timing for emulated nodes:
`uds_p2_min_ms` in `gatewayd.conf` (default 0) puts a floor under P2 and P2*.

## 1. Addressing and transport

| Item | Value |
|---|---|
| Socket | one `CAN_ISOTP` socket per node under update, `SOCK_DGRAM`, non-blocking |
| Request ID | `0x7E0 + i`, i = node number - 1 |
| Response ID | `0x7E8 + i` |
| Padding | `CAN_ISOTP_TX_PADDING`, `CAN_ISOTP_RX_PADDING`, `CAN_ISOTP_CHK_PAD_LEN`, content 0xCC both ways |
| Gateway flow control as receiver | BS 0, STmin 0 (responses are short) |
| Node flow control as receiver | repo 3: BS 8, STmin 1 ms; repo 2: BS 0, STmin 0; the kernel enforces it on transmit |
| Concurrency | at most two updates at once, one per node (GW-UDS-09); telemetry keeps flowing in the same event loop (ADR-0007) |
| Header fallback | `include/compat/gw_isotp.h` defines the ISO-TP ABI when the toolchain's Linux 5.4 headers lack `linux/can/isotp.h` |

Functional addressing (0x7DF) is not used by the updater; TesterPresent is
sent physically to the node under update.

## 2. The sequence as implemented

| State | Request | Expected positive response | Notes |
|---|---|---|---|
| VERIFY_LOCAL | none | n/a | stage 1 verification, section 3; failure ends as REJECTED with no CAN traffic |
| READ_MODE | `22 FD 10` | `62 FD 10 <mode>` | which server answers |
| READ_STATE | `22 FD 00` | `62 FD 00 <32 bytes>` | boot state, section 4 |
| VERIFY_NODE | none | n/a | stage 2 verification; failure ends as REJECTED with no session change |
| SESSION | `10 02` | `50 02 <P2:2> <P2*:2>` | timing applied (with the `uds_p2_min_ms` floor), TesterPresent starts |
| READ_MODE2 | `22 FD 10` | `62 FD 10 <mode>` | mode non-zero means the bootloader now answers |
| ERASE | application: `31 01 FF 00`; bootloader: `31 01 FF 00 44 <base:4> <size:4>` | `71 01 FF 00 [status]` | expect NRC 0x78 per 128 KB sector; a status byte other than 0x00 aborts |
| DOWNLOAD_REQ | `34 00 44 <slot base:4> <image length:4>` | `74 <LFID> <maxNumberOfBlockLength>` | length format nibble 1 to 4 bytes accepted |
| TRANSFER | `36 <bsc> <data>` | `76 <bsc>` | repeated until the image is sent |
| TRANSFER_EXIT | `37` | `77` or `77 <crc32:4>` | CRC-32 compared when present |
| CHECK | `31 01 FF 01` | `71 01 FF 01 <status>` | status 0x00 is pass; anything else aborts |
| RESET | `11 01` | `51 01` | a timeout here counts as success: the node may reset before replying |
| CONFIRM | `22 FD 00` every 2 s | `62 FD 00 <32 bytes>` | until success, rolled back, or the confirm window ends |
| COMMIT | `11 01`, once | `51 01` (or none: the node resets) | when the target slot is still TRIAL and the node has asked to be confirmed: 0xFD00 byte 27 bit 6 (repo 2 v0.2.1), or, from nodes that do not set it, a NODE_STATUS with `trial_boot` and `confirmed` received after the trial reset; then back to CONFIRM. A lost reply is fine (the next poll sees the commit); a negative reply means the node did not reset, so the commit is sent again at a later poll that still shows the request, at most 3 more times (`test_commit_reply_lost`, `test_commit_reset_refused`) |
| ABORT_RESET | `11 01` | any | every abort ends here, then FAILED (GW-UDS-08) |

Session lost: NRC 0x7F (serviceNotSupportedInActiveSession) in ERASE,
DOWNLOAD_REQ, TRANSFER, TRANSFER_EXIT or CHECK means the node reset and is
back in its default session (or is repo 2's recovery server, where 31, 34,
36 and 37 need `10 02` first). A transfer has no resume in repo 2's protocol
version 1, so the tester logs `SESSION_LOST`, goes back to READ_MODE, reads
0xFD10 and 0xFD00 again, chooses the inactive slot and its build again (stage
2 verification included), sends `10 02` and starts again at the erase, at
most `UPD_MAX_RESTARTS` (2) times, then aborts (repo 2's uds-contract.md step
7; `test_session_lost_restarts_at_erase`, `test_session_lost_too_often_fails`).
A node that came back running the other slot, or in recovery, is so
re-targeted instead of being sent the build for the slot it now runs
(`test_session_lost_retargets_other_slot`,
`test_session_lost_retargets_recovery`). Until  the restart went
straight to SESSION with the first target.

The confirm window is `confirm_timeout_s` in `gatewayd.conf`, 150 s: repo
2's 120 s trial deadline plus 30 s, in host time. The M13e test raises it on
its SD copy, because an emulated node behind an emulated bootloader runs
below real time.

Why COMMIT exists (found by M13e): repo 2's
`bs_confirm_current()` only records a confirm request; the bootloader makes
the slot CONFIRMED and active at the next boot. 0xFD00 shows TRIAL until
then, and the request itself is visible only in NODE_STATUS (`confirmed` in
the trial boot). Repo 2's step 13 used to poll for CONFIRMED and active =
new slot with no reset in between; repo 3's T-RENODE-03 sent a second
`11 01`, and so does the gateway. Reported to the coordinator as a contract
gap; repo 2's contract now names it (its): step 13 waits for
the confirm request, step 14 is the commit reset, step 15 is success.

Results stored in the `updates` table: `success` (the node runs the target
slot in application mode, and 0xFD00 shows the slot CONFIRMED `0xA5`, active,
with the image's version: repo 2's step 15), `rolled_back` (after the reset
a 0xFD00 answer showed the node running its old slot in application mode:
it was seen on the new slot and is back on the old one, or never left the
old one in the window), `failed`, `rejected`, or `interrupted` (a gateway
restart found the row still running; the node is reset at start).

Every row also stores the reason for its result (`reason`, the `why` the
updater logs in `UPDATE_RESULT`; column added in store schema 2, older
rows keep NULL). A stage 1 rejection, which happens before any CAN traffic
and before a row would be opened, is stored too: a finished row with result
`rejected`, the image's SHA-256, version and security counter as far as they
were parsed, and the reason, for example `image 0 rejected: <reason>`.
Until  stage 1 rejections reached only the event log
(`test_stage1_rejection_stored`, `test_store_schema_v1_migrates`).

A confirm window that ends without the old slot being seen is `failed`, not
`rolled_back`, and the reason says why: `no answer from the node in N s
after the reset` (silent), `node in bootloader mode M (running slot S)
after the confirm window` (the last 0xFD00 answer had a non-zero mode, for
example recovery with running slot 0xFF), `no valid DID 0xFD00 answer`
(answers, but only malformed ones or NRCs), or `no confirmation in N s`
(the new slot runs but was never committed). Until  every window
that never saw the new slot was reported as `rolled_back`
(`test_never_left_old_slot_is_rollback`, `test_silent_after_reset_is_failed`,
`test_recovery_after_reset_is_failed`).

## 3. Two-stage image verification

The gateway is a filter, not a pipe (GW-IMG-05). It runs repo 2's own
verifier, `image_verify()` from the vendored TSN1 library
(`third_party/tsn-image/`), unchanged. Only the Ed25519 primitive differs:
OpenSSL 3, `EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, ...)` and one-shot
`EVP_DigestVerify()`, instead of repo 2's Monocypher. A bug in either library
then cannot pass a bad image through both the gateway and the node.

The verifier checks a whole slot, so the file is copied into a 384 KB
buffer padded with 0xFF (erased flash) before the call. Roots the gateway
does not have are replaced by an all-zero key, which verifies nothing.

**Stage 1, `imgverify_offline()`, before any traffic.** For each candidate
image (one or two: the A build and the B build): header, sizes, TLVs, hash,
certificate chain and signature against the root keys in
`/etc/gatewayd/node-keys/`, for the slot the header names (byte 0x13).
Golden images are refused here. Any failure is REJECTED and the socket
never sends.

**Stage 2, `imgverify_for_node()`, after `22 FD 00`, before `10 02`.** The
target is the node's inactive slot (B if A runs, A if B runs, A if nothing
runs). The candidate built for that slot is verified again with the node's
application security floor, key serial floor, revoked-root mask and
production flag from DID 0xFD00. A wrong-slot build or a rollback is
REJECTED with no session change (GW-IMG-03, GW-IMG-04).

Then gatewayd computes, with OpenSSL, the SHA-256 and the zlib CRC-32 of
exactly the bytes it will send (header to end of TLVs). The SHA-256 is
stored with the update; the CRC-32 is compared with repo 2's `77` reply
(GW-IMG-06).

## 4. DID 0xFD00 parsing

`node_boot_state_parse()` reads the 32-byte layout of repo 2 spec section
6.13.4 with every multi-byte field **big-endian**, as repo 2 specifies
("Numeric byte order on the wire: big-endian"):

| Bytes | Field |
|---|---|
| 0 | mode (as 0xFD10: 0 application, 1 recovery, 2 programming) |
| 1 | active slot |
| 2 | running slot (0 A, 1 B, 2 golden/recovery, 0xFF none) |
| 3 to 5 | state of A, B, golden |
| 6 | trial attempts |
| 7 | last reason |
| 8 to 19 | versions of A, B, golden (packed semver, u32 each) |
| 20 to 23 | application security floor |
| 24 to 25 | key serial floor |
| 26 | revoked-root mask |
| 27 | flags (bit 1 production profile, bit 5 trial in progress, bit 6 confirm requested, repo 2 v0.2.1) |
| 28 to 31 | metadata sequence number |

A response shorter than 32 data bytes, or a running slot other than A, B,
golden or none, is malformed and aborts the update with a reset. A node
running its golden image (running slot 2, recovery) is accepted and updated
into slot A.

## 5. Timing

| Item | Value | Where |
|---|---|---|
| P2, P2* defaults | 50 ms, 5,000 ms (contract values from `can_ids.yaml`) | `uds_init()` |
| P2, P2* in use | from the `50 02` response: P2 in ms, P2* in 10 ms units; defaults if absent or zero | `uds_apply_session_timing()` (GW-UDS-03) |
| NRC 0x78 | re-arms the timer to P2*; not an error | `handle_pdu()` |
| 0x78 total | 60 s from the end of the request, then timeout | `UDS_PENDING_LIMIT_MS` |
| P2 start | single frame: at `write()`; multi-frame: when the socket reports `EPOLLOUT`, which the kernel withholds until the last consecutive frame has left | `transmit()`, `tx_complete()` |
| Transmit allowance | P2* plus 5 s for a multi-frame request to leave | `UDS_TX_ALLOWANCE_MS` |
| TesterPresent | `3E 80` every 2,000 ms while the session is active, also while a response is awaited (held back only while our own request is still leaving the socket); S3 on the node is 5,000 ms. Until  it paused during requests, and M13e saw a node drop its session mid-download | `UDS_TESTER_PRESENT_MS` (GW-UDS-04) |
| Retries | a timeout resends the same request up to 3 times; NRC 0x21 is retried after 100 ms up to 20 times | `UPD_MAX_RETRIES`, `UPD_BUSY_*` |

A positive response is matched by its SID and, for the services that echo
an identifier, those echoed bytes: the DID for `22`, the routine control
type and routine id for `31`, and the sub-function for `10`. A late or
stale positive response whose echo does not match the request, a `7F 3E` to
a suppressed TesterPresent, or any other tester's traffic is counted in
`st.unexpected` and ignored, not aborted as spec 6.10's failure table says:
the gateway assumes a single tester on the bus, and both a benign
`7F 3E` and a stale echo of one of its own earlier requests are harmless
(`handle_pdu()`).

## 6. Blocks and the sequence counter

- Block data length = `maxNumberOfBlockLength` from `74` minus 2 (the value
  counts the SID and the bsc), capped at 4,093 bytes so a TransferData
  request never exceeds one 4,095-byte ISO-TP PDU (GW-UDS-05). That gives
  2,048 bytes per block for repo 3 and 1,024 for repo 2.
- The bsc starts at 0x01 and wraps from 0xFF to 0x00. A timeout resends the
  same block with the same bsc; repo 2 acknowledges a repeated last block
  without reprogramming. A `76` with another bsc resends the current block,
  and aborts after 3 mismatches (GW-UDS-06).

## 7. NRC handling

Every negative response is logged with its name (`uds_nrc_name()`) and
stored with the update (GW-UDS-07). The decision table is
`upd_nrc_action()`:

| NRC | Name | Action |
|---|---|---|
| 0x78 | requestCorrectlyReceivedResponsePending | wait up to P2* again, 60 s total |
| 0x21 | busyRepeatRequest | retry after 100 ms, up to 20 times, then abort |
| 0x10 | generalReject | abort |
| 0x11, 0x12 | serviceNotSupported, subFunctionNotSupported | abort |
| 0x13 | incorrectMessageLengthOrInvalidFormat | abort |
| 0x22 | conditionsNotCorrect | abort (repo 3 sends it for `10 02` while its own image is still on trial) |
| 0x24 | requestSequenceError | abort |
| 0x31 | requestOutOfRange | abort |
| 0x33, 0x35 | securityAccessDenied, invalidKey | abort |
| 0x70, 0x71 | uploadDownloadNotAccepted, transferDataSuspended | abort |
| 0x72 | generalProgrammingFailure | abort |
| 0x73 | wrongBlockSequenceCounter | abort |
| 0x7E, 0x7F | not supported in the active session | abort |
| 0x93 | voltageTooLow | abort |
| other | unknown | abort |

Abort always sends `11 01`; repo 2 never boots an incomplete or unverified
slot, so the node returns on its old image.

## 8. Contract differences between repos 2 and 3

These were found while implementing the tester. They are **reported to the
coordinator and not changed** in any repo. gatewayd handles each as noted.

| # | Point | Repo 2 (bootloader) | Repo 3 (application) | gatewayd today |
|---|---|---|---|---|
| 1 | Erase request | `31 01 FF 00 44 <addr:4> <size:4>` | `31 01 FF 00`, no arguments | reads 0xFD10 after `10 02` and sends the matching form |
| 2 | `74` maxNumberOfBlockLength | 0x0402 (1,026) | 0x0802 (2,050) | sizes blocks from the response |
| 3 | `37` reply | `77 <crc32:4>`, big-endian | `77` | compares the CRC-32 when present |
| 4 | DID 0xFD00 byte order | "big-endian" for every DID | "all multi-byte fields are little-endian ... except where inherited from repo 2"; 0xFD00 to 0xFD02 use repo 2's layouts | parses big-endian; repo 3's wording should say "big-endian" for 0xFD00 to 0xFD02 explicitly |
| 5 | Software version DID | 0xF181, 4 bytes, packed semver of the active image | 0xF189, 8 bytes: major, minor, patch, build, 4 bytes of commit hash | reads neither; versions come from 0xFD00 |
| 6 | 0xF191 hardware number | 8 bytes: board ID, board revision, flash KB, MCU 0x0413 | 4 bytes: revision letter (ASCII), accelerometer WHO_AM_I, BME280 chip ID, reserved | reads neither |
| 7 | Board revision for the HW_ID check | the image's hardware-ID TLV has a board revision range; the verifier needs the node's revision as a number | no numeric revision; 0xF191 gives a letter | uses `node_board_rev = 1` and `node_flash_kb = 1024` from `gatewayd.conf`; needs an agreed source |
| 8 | DID 0xFD10 | defined; "repo 3 answers 0x00" | not in `uds-application.md` nor in `can_ids.yaml`'s DID list | reads it twice. M13e confirmed repo 3's application answers NRC 0x31; the tester now takes NRC 0x31 to mean "application server": before the session it reads the mode from 0xFD00 byte 0, after `10 02` it uses the application's erase form (`test_application_without_fd10`). Reported to the coordinator |
| 9 | 0xF18C serial | 24 ASCII hex characters | 12 raw bytes | not read |
| 10 | Erase positive response | `71 01 FF 00 00` | "status record `71 01 FF00`", no status byte stated | accepts both |
| 11 | 0xFF01 status codes | the repo 2 reason code | 0x00 to 0x06, repo 3's own list | only 0x00 is pass; other values are logged raw |
| 12 | Session path | step 4 sends `10 03` before `10 02` | `10 02` accepted from any session | sends `10 02` directly |

**Spec 6.10 table against the contracts.** The spec's own table predates
the reconciliation in `00-index.md` and differs from both contracts:
`22 F1 89` for the version; 0xFD00 as `<active> <inactive_base:4>
<inactive_size:4>`; 0xFD01 as a 4-byte security counter; no 0xFD10; the
erase always with address and size. The contracts define 0xFD00 as the
32-byte boot state (the security floor is in bytes 20 to 23), 0xFD01 as the
boot share and measured-boot log, and 0xFD02 as counters. gatewayd follows
the contracts. The spec table should be updated to match.

## 8a. Bus-wide quiet mode

Repo 3's RoutineControl 0xFF02 puts a node into Stop. A quiet node wakes on
any CAN frame (a falling edge on CAN RX; the first frame is lost while its
clocks restart), so it cannot tell who woke it. The coordinator decided
() that quiet is therefore a property of the whole bus:

| Command | What gatewayd does |
|---|---|
| `gwctl quiet [TIMEOUT_S]` | `10 03`, then `31 01 FF02 <timeout:2>` to every online node (0 = until woken), and stops its own periodic transmissions (the heartbeat); refused while an update runs; logs `BUS_QUIET` |
| `gwctl wake` | the heartbeat resumes; its first frame is the wake edge (lost), the next ones arrive; logs `BUS_AWAKE` |
| a node's timeout expires | it wakes and sends NODE_STATUS, whose edge wakes the others; once a node that reported `node_state` 8 (QUIET) reports another state, gatewayd resumes the heartbeat and logs `BUS_AWAKE` |

`gwctl status` shows `"bus":{"quiet":...,"timeout_s":...,"wakes":...}`.
Quieting one node on a busy bus is pointless: the next frame wakes it.
The rules are in `gatewayd/src/quiet.c` (`test_quiet_bus_rules`); the
gateway's side runs against `tools/node_sim.py` on vcan
(`test_quiet_and_wake_on_vcan`, `test_quiet_ends_on_a_node_timeout_on_vcan`,
`test_quiet_refused_during_an_update`); Stop current and wake latency are
measured on the bench only (`test_hil_m13_quiet_stop_current_and_wake_latency`).

## 9. Tests

| Test | What | Status |
|---|---|---|
| T-HOST-11 to T-HOST-17 | happy path, both erase forms, 0x78, P2*, retries, TesterPresent, block sizing, bsc wrap, NRC table, abort reset | Me passes |
| T-HOST-18 to T-HOST-21 | malformed, good, tampered, unknown key, low counter, oversize, wrong hardware ID images | Me passes |
| T-HOST-22 | a rejected image produces no send | Me passes |
| (no ID) | the abort and confirm branches: malformed 0xFD00, a node in recovery updated into slot A, erase status, malformed `74`, CRC-32 mismatch in `77`, bsc mismatch in `76`, lost and refused commit reset, `updater_abort()`, silent or recovering node after the reset, lost session re-targeting, stage 1 rejection stored | passes |
| T-QEMU-09, T-QEMU-10 | two nodes against `node_sim.py`, NRC and delay injection | written, not yet run |
| T-HIL-14, T-HIL-31, T-FI-08, T-FI-09, T-LA-04 | real node, throughput, power cuts, bus capture | written, pending hardware |
