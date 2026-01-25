# Changelog

Format: Keep a Changelog. Versioning: semantic, with a MAJOR bump whenever the image format,
the boot state record or the UDS contract changes incompatibly. `hdr_version` of the image format
is separate (currently 1).

## [Unreleased]

## [0.2.4]

M10 measured: MCUboot built for the board in both modes and compared with this bootloader in Renode.
No change to the firmware's behaviour in any shipped profile, the image format, the boot state record
or the UDS contract.

### Added

- comparison/mcuboot/measure.sh and comparison/mcuboot/renode/cmp_boot.robot: both bootloaders
  measured the same way in Renode, as instructions from the bootloader's Reset_Handler to the
  application's entry on two boots with a small and a 64 KB image, plus the sector erases of a
  swap-move upgrade counted at the flash controller.
- docs/comparison.md section 6 and comparison/mcuboot/results.md filled in. MCUboot v2.1.0 (Zephyr
  v3.7.0, same arm-none-eabi-gcc 13.2.1): 35,334 bytes direct-XIP and 39,670 swap-move against
  30,252 here; 2.79 million boot instructions for a small image against 7.12 million here, the gap
  being measured boot of the first stage and the certificate's second Ed25519 check; five 128 KB
  erases for a swap-move upgrade against three here. Silicon timing stays pending hardware (HIL-20).
- docs/toolchain.md and one pinned requirements.txt for the Python environment.

### Changed

- `TSN_BOOT_CATCH_MS` in boot/boot_cfg.h is a guarded default (200 ms) so the measurement build can
  compile the dev boot-catch window out; every shipped profile keeps the value it had.
- First-party C reformatted with the repository clang-format, one pinned clang-format check for CI and
  the release check.
- scripts/fuzz.sh and the FI-01 runner write under build/, not over tracked evidence.
- README: M10 is done; the M10 rows of docs/comparison.md describe the measured build and the setup.

### Fixed

- comparison/mcuboot: a stray trailing line in 12 files broke dtc; the overlays deleted partitions the
  board does not define; the direct-XIP fragment named a Kconfig option MCUboot v2.1 does not have
  (it has no downgrade prevention in that mode; swap-move now enables it with the security counter).
- The release check takes each step's status from the command, not from the pipe's tail; it creates
  build/renode before writing the summary; its executable bit is restored.
- CI checks out repo 1 and builds the signing venv for the firmware jobs and runs them with the venv's
  Python.

### Verified

- EM-08 over vcan1 (it had been skipped while vcan was down): PASS, 55.16 s.
- The full release check for 0.2.4: build/release-check-0.2.4.log.

## [0.2.3]

The four repository gaps the guide found, closed. No change to the firmware's behaviour, the image
format, the boot state record or the UDS contract.

### Changed

- tools/ceremony/ceremony.py now does every step of docs/key-ceremony.md: it certifies the first
  image key (APP and GOLDEN, serial 1) and the first DIAG key (DIAG, serial 9) under root 0, checks
  both certificates against root 0's public key, and writes root_keys_prod.c from the three root
  public keys with the same generator as `tsnsign roots` (now `root_table_c()` in tsnsign.cli). It
  refuses an output directory inside the repository. TOOL-05 runs the whole ceremony in a temporary
  directory and checks the certificates, the C table and a production image signed with the new key.
- SB-HO-01 names the CCM stack top `(0x10000000, 0x10010000]` as well as SRAM, as the code
  (`tsn_msp_valid()`), the image format and tsnsign have accepted since the CCM contract change.
- The emulator CAN pacing is one value: 10 ms between consecutive frames (`CAN_GAP_US` in
  test/renode/TsnTester.py), the value the suites use; docs/emulator-vs-hardware.md said 5 ms, the
  smallest gap that worked, and now says why the suites keep the margin.
- README's milestone table shows the v0.2.x status of every milestone.

### Fixed

- EM-15 waited a fixed 10 s of wall time after the reset before reading the boot share. The first
  v0.2.3 release check, on a loaded machine, read the magic (written early) with the mode still 0
  (written at the jump) and failed. It now waits up to 120 s for the mode byte to be set; no Renode
  suite sleeps on wall time any more.

### Added

- CI-13 (`scripts/ci-keys.sh`, in the release check and the workflow): no file outside keys/dev/ may
  be named like a private key or passphrase or hold a PEM private key. .gitignore hides such files.

## [0.2.2]

Two defects found while writing the guide: a fault-injection campaign that tested less than it
claimed, and a production image over its size gate with no release check to notice.

### Fixed

- FI-02 cut only 44 of its 76 runs in v0.2.0 and v0.2.1: each run waited for two slot switches
  while the window was counted over three, so operations 22 to 37 were never cut and their rows
  read `no cut` but PASS. Runs now switch until the cut lands and then demand two more
  re-installs; a cut that never lands fails. Rerun: 76 cuts landed, 76 PASS
  (test/fi/results/results.md).
- fw-prod was over SB-SIZE-01 (30,720 bytes of .text + .data) since the repo 1 v0.9.3 pin, at
  30,924 by the map. `boot/minlibc.c` replaces newlib-nano's unrolled memcpy, memmove, memset and
  memcmp (828 bytes) with byte loops, built with -fno-tree-loop-distribute-patterns; fw-prod is
  now 30,216 bytes, 504 under the gate. No security behaviour changes; CI-07 passes. LTO was
  tried (29,512 bytes) and rejected: it cloned `main` into `main.isra.0`, which defeats the CI-07
  check of where the FIH comparisons live.

### Changed

- release-check.sh runs CI-04 (the size gate). Until now only the GitHub workflow ran it.

## [0.2.1]

Contract clarifications from the gateway's whole-system runs (repo 4 M13e), and one additive
field. No change to the image format or the boot state record.

### Added

- DID 0xFD00 byte 27 bit 6, confirm requested: set while the running TRIAL slot has a pending
  confirm request, cleared by the commit at the next boot. `bs_fd00_flags()` in `lib/bootstate`
  computes it from any `bs_state_t` and `uds_did_fd00_encode()` ORs it in, so the bootloader and
  the application report the same value. Unit tests in test_bootstate and test_uds.

### Changed

- UDS contract section 5: the commit needs a reset. Wait for the confirm request (0xFD00 bit 6,
  or NODE_STATUS), send `11 01`, and read CONFIRMED after the reboot. The old text polled 0xFD00
  for CONFIRMED with no reset and a literal tester waited forever.
- The application's boot OK mark (write 0 to RTC_BKP1R once healthy, SB-REC-06) is now in the
  image format document, not only in the requirements. Without it the sixth boot enters recovery
  with reason 3.
- UDS contract: the recovery banner reasons, and that the recovery server starts in the default
  session, so 0x31, 0x34, 0x36 and 0x37 answer NRC 0x7F until `10 02`.

## [0.2.0]

Emulator phase complete: the firmware runs on Renode for every milestone through M9 and M11;
hardware-only tests are written and pending the bench. Built against repo 1 v0.9.3.
Verified by scripts/release-check.sh: unit, Python and hardware-test collection, CI-07, CI-02,
traceability, reproducible build, and every Renode suite (EM-01 to EM-15, FI-02, FI-05).

### Added
- `lib/layout/tsn_board.h`: board ID, revision and flash size, published for repos 3 and 4.
- Boot share: `reset_cause` decoded with repo 1's `bm_reset_cause_t` values; raw RCC_CSR flags in the
  new `csr_flags` byte (formerly reserved).
- The bootloader for the STM32F407 on repo 1's startup code, with a lean register-level HAL (ADR-13):
  dev 31,344 bytes, prod 30,804, both under the 32 KB of S0 and S1; the prod image is reproducible.
- UDS over CAN (ISO-TP) and over the COBS UART link; recovery mode, golden image, measured boot and the
  boot share.
- `lib/keys`: the root key table published as `tsn::root_keys` (requested by repo 3).
- `tools/tsn-tester`: UDS client and UART, CAN links; `tools/renode`: system memory, ADC and option-byte
  models, the FI-02 power-cut hook, `make_store.py`; `docs/renode-bringup.md` for other repos.
- Renode suites EM-01 to EM-15 (EM-08 through the SocketCAN bridge on vcan1), FI-02 and FI-05.
- `test/hil`: HIL-01 to HIL-20, LA-01 to LA-06, FI-03 to FI-15 on the board, skipped as pending hardware;
  the fw-hil build with the bench hooks they need.
- CI scripts: FIH disassembly check (CI-07), reproducible build (CI-08), SBOM (CI-09), symbol check
  (CI-02), static analysis (CI-05).
- Unit tests UT-40 (option bytes) and UT-41 (MPU table).
- Results: FI-01 473,946 cuts over two builds and FI-02 76 cuts, 0 FAIL; eight-hour fuzz runs of FZ-01
  and FZ-02 with no finding.

### Changed
- Image format: the initial stack pointer may be in CCM as well as SRAM (repo 1 and repo 3 put the
  main stack there); reported as a contract change.
- UART link frames start with a 0x00 delimiter as well as ending with one.
- `boot/root_keys*` moved to `lib/keys/`.

### Fixed
- FIH: the compiler had moved both comparisons of `fih_eq_success()` after the random delay (found by
  CI-07); the results are now volatile.
- The production profile did not compile (boot-catch window guarded by a C `if` on a constant 0).
- Build ID made two clean builds differ; source and build paths are now mapped out of debug info.
- FI-01 harness: an unreachable fill level hung the 4-record campaign.

## [0.1.0]

First published contracts, for repos 3 and 4. Verified on the host only.

### Added
- `lib/bootstate`: log-structured boot state store in S2/S3 with the CONFIG record (node number),
  API version 1; OTP thermometer counters for the production profile.
- `lib/image`: TSN1 header and TLV parser and the certificate chain verifier, with the reason codes
  of docs/image-format.md.
- `lib/crypto`: SHA-256 (FIPS 180-4) and the Ed25519 wrapper over Monocypher 4.0.2, which also
  rejects non-canonical encodings and small-order keys.
- `lib/transport`: zlib CRC-32, COBS, ISO-TP. `lib/uds`: the UDS server and programming services.
- `boot/`: the boot decision state machine, boot core, handoff checks and measured boot.
- `tools/tsnsign`: keygen, cert, sign, verify, inspect, bundle, roots, PKCS#11 signer; the key
  ceremony script.
- Tests: unit tests UT-01 to UT-43 (host part), FI-01 exhaustive power-cut campaign, FZ-01 to FZ-04,
  TOOL-01 to TOOL-06 (TOOL-04 pending the softhsm2 package), shared image vectors.
- Docs: threat model, ADR-01 to ADR-12, image format, UDS contract, requirements and traceability.
