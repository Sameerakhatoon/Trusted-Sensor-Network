# Requirements

Every requirement of the design specification (02-secure-bootloader.md, section 6
and 7.7), with its ID. `tools/trace/check_trace.py` (CI-12) checks that each one
maps to at least one test in [traceability.md](traceability.md) and that each
named test exists in the tree.

| ID | Requirement |
|---|---|
| SB-PROT-01 | In the production profile the bootloader shall verify that RDP is at Level 1 (any value other than `0xAA` and `0xCC` in the RDP byte, RM0090 s3.7.3) and shall report the level in DID 0xFD00. |
| SB-PROT-02 | In the production profile the bootloader shall verify that nWRP0, nWRP1 and nWRP11 are 0 (RM0090 s3.9.9: 0 means write protection active) and shall report the WRP mask in DID 0xFD00. |
| SB-PROT-03 | The bootloader shall program option bytes only in the provisioning step (6.2.5) of the production profile, never during a normal boot, and never in the dev profile. |
| SB-PROT-04 | Before every jump to an application, the bootloader shall lock the option control register until the next reset by writing an invalid key sequence to FLASH_OPTKEYR (RM0090 s3.9.9: after a wrong sequence OPTLOCK "remains set until the next reset"), with any resulting bus fault masked as described in 6.2.3. |
| SB-PROT-05 | At every boot the bootloader shall check that the protection state matches the profile (RDP level, WRP mask, BOR level, WDG_SW) and shall set `PROT_MISMATCH` in the boot share and DID 0xFD00 if not. A mismatch shall not prevent booting. |
| SB-PROT-06 | The production profile shall set BOR_LEV to level 3 and WDG_SW to 0 (hardware watchdog). |
| SB-PROT-07 | The bootloader shall reconfigure the IWDG within 50 ms of reset, before clock setup and image verification, because in hardware watchdog mode the IWDG starts at reset with its default prescaler and reload. |
| SB-BOOT-01 | On every reset the bootloader shall run the sequence in 6.3.2 and shall jump only to an image that passed full verification (SB-CRY-01) during the same boot. |
| SB-BOOT-02 | The bootloader shall implement the global modes NORMAL, TRIAL, ROLLBACK, GOLDEN and RECOVERY, and the per-slot states EMPTY, PENDING, TRIAL, CONFIRMED and BAD, with the transitions in 6.3.4 and no others. |
| SB-BOOT-03 | When a slot is PENDING, the bootloader shall verify it, write a TRIAL record with `attempts = 1` before the first jump, and boot it in TRIAL mode. |
| SB-BOOT-04 | When the trial slot is still TRIAL at reset, the bootloader shall write a record with `attempts` incremented before jumping again; when `attempts` would exceed `TSN_MAX_TRIAL_ATTEMPTS` (default 3) it shall mark the slot BAD and roll back to the last CONFIRMED slot. |
| SB-BOOT-05 | Every reset during a trial shall count as one attempt, whatever its cause. Rationale: Renode does not model the RCC_CSR reset flags (the FastBit reliability lab found it keeps `0x0E000000` on every boot), and on hardware a power loss during a trial is rare and absorbed by the attempt limit. |
| SB-BOOT-06 | When the active CONFIRMED slot fails verification, the bootloader shall boot the other slot if it is CONFIRMED, verifies, and satisfies the floor, and shall record a ROLLBACK event with reason `VERIFY_FAIL`. |
| SB-BOOT-07 | When neither slot is bootable, the bootloader shall boot the golden image if it verifies, else enter RECOVERY. |
| SB-BOOT-08 | The bootloader shall enter RECOVERY when PA0 is held for at least 100 ms at reset, when RTC_BKP0R holds the programming-request magic `0x50524F47` ("PROG"), when the consecutive-failure counter in RTC_BKP1R reaches 5, or when no image is bootable. |
| SB-BOOT-09 | The bootloader shall offer a configurable boot-catch window (200 ms in dev, 0 in prod) in which a UDS 0x10 0x02 request on CAN or UART enters RECOVERY. |
| SB-BOOT-10 | On the first boot after the application confirmed a trial, the bootloader shall re-verify the image and commit it (raise the floors, make it active) before booting it. |
| SB-BOOT-11 | The bootloader shall not write to flash on a NORMAL boot with no pending work. |
| SB-HO-01 | Before jumping, the bootloader shall check that the image's initial MSP lies within `(0x20000000, 0x2001F800]` (SRAM below the boot share) or `(0x10000000, 0x10010000]` (the top of CCM, where repo 1's linker template and repo 3 put the main stack) and is 8-byte aligned, and that the reset vector lies inside the image payload with bit 0 set (Thumb). |
| SB-HO-02 | The bootloader shall de-initialise every peripheral it used (USART2, CAN1, ADC1, RNG, SysTick, trace pins back to analog mode), clear all NVIC enable and pending bits, and restore RCC to HSI with the PLL off (ADR-12). |
| SB-HO-03 | The bootloader shall set VTOR to the image's vector table, set MSP, clear CONTROL (privileged, MSP, no FPU context) and branch to the reset vector. |
| SB-HO-04 | The bootloader shall disable its MPU configuration before the jump; the application configures its own. |
| SB-HO-05 | The bootloader shall zero its own RAM (bss, buffers, and stack below the current frame), except the boot share, before the jump. |
| SB-HO-06 | The bootloader shall leave the IWDG running. |
| SB-META-01 | Boot state shall be stored as an append-only log of fixed 64-byte records in two 16 KB sectors (S2, S3), each record carrying a 32-bit sequence number and a CRC-32 over its first 60 bytes. |
| SB-META-02 | The current state shall be the valid record (magic, version and CRC correct) with the highest sequence number across both sectors. |
| SB-META-03 | A writer shall program a record only into a 64-byte location that reads entirely `0xFF`, in ascending address order, word by word, with the CRC word last. |
| SB-META-04 | Each record shall carry the first 8 bytes of the SHA-256 digest of each slot image it describes, and the bootloader shall ignore slot state whose digest prefix does not match the image now in that slot. |
| SB-META-05 | When the active sector has no blank location, the writer shall erase the other sector (which by construction holds only older records), write its sector header, and then write the new record there. It shall never erase the sector that holds the newest valid record. |
| SB-META-06 | Each sector shall begin with a 64-byte header holding a magic, an erase count and a CRC, so that wear can be reported. |
| SB-META-07 | After a power cut at any point of any metadata operation, SB-META-02 shall return either the state before the operation or the state after it. |
| SB-META-08 | The metadata code shall be the same source in the bootloader and in repo 3 (`lib/bootstate`), and only the operations listed in 6.5.4 shall be exposed to the application. |
| SB-META-09 | Metadata writes shall be counted and reported in DID 0xFD02. |
| SB-CTR-01 | Every image shall carry a 32-bit security counter in its protected TLVs, independent of the semantic version. |
| SB-CTR-02 | The bootloader shall refuse to trial or boot an application image whose security counter is below the effective application floor, and a golden image whose counter is below the effective golden floor. |
| SB-CTR-03 | An image whose counter equals the floor shall be accepted, as in MCUboot [1], so that releases that fix no security bug leave the previous image bootable as a fallback. |
| SB-CTR-04 | The bootloader shall raise a floor only at commit (T7), never at install or trial. |
| SB-CTR-05 | In the production profile the effective floor shall be the maximum of the flash floor and the OTP thermometer value, and the bootloader shall program OTP to catch up with the flash floor after every commit and at every boot where OTP is behind. |
| SB-CTR-06 | In the production profile the bootloader shall set and report `otp_tamper` if any OTP counter block is locked, or if OTP is ahead of the flash floor by more than one commit can explain. |
| SB-CTR-07 | The dev profile shall never write OTP. |
| SB-IMG-01 | An image shall consist of a 512-byte header region, the payload, a protected TLV area and an unprotected TLV area, contiguous, starting at the slot base. |
| SB-IMG-02 | All multi-byte fields in the image shall be little-endian. (UDS payloads in 6.13 are big-endian, as ISO 14229 is.) |
| SB-IMG-03 | The parser shall check every length against the bytes remaining before reading, shall reject overlapping or out-of-slot areas, and shall never read outside `[slot base, slot base + slot size)`. |
| SB-IMG-04 | The protected TLV area shall contain exactly one each of SEMVER, SEC_COUNTER and HW_ID; the unprotected area shall contain exactly one each of SHA256, KEY_CERT and ED25519_SIG, in that order. |
| SB-IMG-05 | The SHA-256 digest shall cover the bytes from the slot base up to the end of the protected TLV area, including the header fill and the payload padding. |
| SB-IMG-06 | An unknown protected TLV type with bit 15 set (critical) shall cause rejection; an unknown type with bit 15 clear shall be ignored. |
| SB-IMG-07 | `load_addr` shall equal the slot base plus `0x200` for the slot the image is being verified in, and `slot_id` shall name that slot. |
| SB-IMG-08 | HW_ID shall match the compiled-in board ID, the board revision shall be within the image's range, and `flash_kb` shall equal the flash size register at `0x1FFF7A22` (check RM0090 s39, device electronic signature). |
| SB-IMG-09 | `payload_size` shall be a multiple of 4 and at most the slot size minus `0x200` minus the 1 KB TLV reserve (`0x5FA00` for A and B, `0x1FA00` for golden). |
| SB-IMG-10 | The header fill (offsets `0x20` to `0x1FF`) shall be `0xFF`, and header reserved words shall be 0. |
| SB-IMG-11 | At install verification (routine 0xFF01 and the app's pre-verification), every byte from the end of the unprotected TLV area to the end of the slot shall read `0xFF`. |
| SB-CRY-01 | Full verification of an image shall consist of, in order: header checks (6.7), TLV parse, HW_ID, security counter, vector sanity (SB-HO-01), SHA-256 recomputation and comparison, certificate checks and certificate signature, image signature; and, at install only, the tail blank check. Any failure shall stop verification with the reason code of 6.8.4. |
| SB-CRY-02 | SHA-256 shall be this repo's own implementation of FIPS 180-4 [38], validated against the NIST CAVP SHA-256 byte-oriented vectors [37] and differentially against Python's `hashlib` on random inputs. |
| SB-CRY-03 | Ed25519 verification shall use Monocypher's `crypto_ed25519_check()` from a vendored, hash-pinned 4.0.x release [28], and shall pass the RFC 8032 section 7.1 test vectors [12] and the Wycheproof Ed25519 vectors [36], including rejection of non-canonical S values. |
| SB-CRY-04 | The certificate signature shall be over `"TSN1-KC"` (7 ASCII bytes) followed by certificate bytes 0x00 to 0x2F; the image signature over `"TSN1-IMG"` followed by the digest (ADR-05). |
| SB-CRY-05 | Full verification of a 384 KB image shall complete in under 400 ms at 168 MHz (target 300 ms), measured with the DWT cycle counter and TP_VERIFY. |
| SB-CRY-06 | The bootloader shall not need any secret key for verification. |
| SB-CRY-07 | The final accept decision shall be fault-injection hardened as in 6.8.5. |
| SB-KEY-01 | The bootloader shall contain exactly three root public keys (indexes 0, 1, 2) in `.rodata` inside S0 and S1, and no private key. |
| SB-KEY-02 | An image shall be accepted only through a valid certificate chain: root (not revoked) signs the key certificate; the certified key signs the image. |
| SB-KEY-03 | Production builds shall reject certificates with the DEV flag and shall contain only production root keys; dev builds shall contain only dev root keys. |
| SB-KEY-04 | The certificate's key usage shall include the image type (APP for application images, GOLDEN for the golden image). |
| SB-KEY-05 | The bootloader shall reject a certificate whose key serial is below the effective key serial floor. |
| SB-KEY-06 | At commit, the bootloader shall raise the key serial floor to the image's MIN_KEY_SERIAL TLV value if present and higher. |
| SB-KEY-07 | At commit, the bootloader shall revoke the roots named in a REVOKE_ROOTS TLV only if every named index is lower than the index of the root that signed this image's certificate, and shall record the revocation in metadata and, in production, in OTP block 6. |
| SB-TOOL-01 | `tsnsign` shall provide the subcommands `keygen`, `cert`, `sign`, `verify`, `inspect` and `bundle`, each with `--help` and documented exit codes (0 success, 1 verification failure, 2 usage error, 3 key or token error). |
| SB-TOOL-02 | `sign` shall accept a raw binary or an ELF built for a slot, shall check the link address against the requested slot, shall fill the header and append the TLV areas exactly as in 6.7, and shall refuse to overwrite a non-`0xFF` header region. |
| SB-TOOL-03 | `verify` shall implement the same checks and reason codes as the device (6.8.4) given a root key file and optional floors. |
| SB-TOOL-04 | `inspect` shall print every header field, every TLV, the digest, and the certificate chain, and with `--json` shall emit machine-readable output. |
| SB-TOOL-05 | `bundle` shall package the slot A, slot B and optional golden images with a `manifest.json` and a detached Ed25519 signature of the manifest by the image key. |
| SB-TOOL-06 | Signing shall support a PKCS#11 backend selected by a `pkcs11:` key URI (RFC 7512 style), tested in CI against SoftHSM2. |
| SB-TOOL-07 | The tool shall never print private keys and shall refuse to write an unencrypted private key unless `--dev` is given. |
| SB-TOOL-08 | `sign` shall record each signature (UTC time, input SHA-256, output SHA-256, key fingerprint, version, counter) in an append-only `signing-log.jsonl`. |
| SB-UART-01 | The UART link shall run on USART2 at 115200 baud 8N1 by default, with 921600 baud selectable at build time. |
| SB-UART-02 | Each frame shall be `COBS(type || data || CRC32_LE(type || data))` followed by one `0x00` delimiter [33]; type `0x01` carries a UDS PDU in either direction, `0x02` a log line (device to host), `0x03` the recovery banner (device to host). |
| SB-UART-03 | The decoder shall discard any frame whose decoded length exceeds 1,040 bytes, whose COBS encoding is invalid, or whose CRC fails, and shall resynchronise at the next `0x00`; discards shall be counted (DID 0xFD02). |
| SB-UART-04 | Reception shall use DMA in circular mode into a 2 KB buffer so that no byte is lost while the CPU is busy with hashing. |
| SB-UART-05 | The UDS server shall apply the same session, timing and NRC rules on UART as on CAN. |
| SB-ISO-01 | CAN1 shall run classic CAN 2.0B at 500 kbit/s with APB1 at 42 MHz: prescaler 6, BS1 = 11 tq, BS2 = 2 tq, SJW = 1 tq (14 tq per bit, sample point 85.7 percent). The bit-timing register fields are written as value minus one (RM0090 s32, CAN_BTR). |
| SB-ISO-02 | ISO-TP shall use normal addressing with 11-bit IDs: physical request `0x7E0 + n`, physical response `0x7E8 + n`, functional request `0x7DF`, where n (0 to 7) is the node index, equal to the node number minus 1, read from the CONFIG record in the S2/S3 store (default 0 if absent). |
| SB-ISO-03 | Transmitted frames shall always have DLC 8 with padding byte `0xCC`; received single frames with DLC below 8 shall be accepted. |
| SB-ISO-04 | The receiver shall accept messages up to 1,100 bytes and shall answer a First Frame announcing more with a Flow Control frame of status overflow (FS = 2). |
| SB-ISO-05 | The node's Flow Control shall send BS = 0 and STmin = 0 by default (both configurable), and the node shall honour the tester's BS and STmin when it sends multi-frame responses. |
| SB-ISO-06 | Timeouts: N_Bs 1,000 ms waiting for Flow Control, N_Cr 1,000 ms waiting for a Consecutive Frame; a sequence number error aborts the reception. |
| SB-ISO-07 | Received frames shall be moved from FIFO 0 into a 32-frame software ring by the FIFO 0 message-pending interrupt; FIFO overruns shall be counted (DID 0xFD02). |
| SB-ISO-08 | Bus-off shall be recovered automatically (ABOM = 1) and counted. |
| SB-UDS-01 | The bootloader shall implement services 0x10, 0x11, 0x22, 0x27 (build option), 0x31, 0x34, 0x36, 0x37 and 0x3E exactly as specified in 6.13.3, and shall answer any other service ID with NRC 0x11 serviceNotSupported. |
| SB-UDS-02 | Positive responses shall be the request SID plus 0x40; negative responses shall be `7F <SID> <NRC>`. |
| SB-UDS-03 | Every request shall be length-checked before any field is read; a wrong length shall give NRC 0x13. |
| SB-UDS-04 | The bootloader shall announce P2server_max = 50 ms and P2*server_max = 5,000 ms in its 0x10 response and shall send NRC 0x78 responsePending before any operation that may exceed 50 ms, repeating it at least every 2,000 ms. |
| SB-UDS-05 | In the programming session, the S3 server timer shall be 5,000 ms; on expiry the bootloader shall abort any transfer (the target slot stays EMPTY) and return to the default session. |
| SB-UDS-06 | Services 0x31 (routines 0xFF00, 0xFF01), 0x34, 0x36 and 0x37 shall be accepted only in the programming session; otherwise NRC 0x7F serviceNotSupportedInActiveSession (or 0x31 requestOutOfRange for an unknown routine). |
| SB-UDS-07 | When built with `TSN_SECURITY_ACCESS=ON`, routine 0xFF00 and service 0x34 shall additionally require security level 0x01 unlocked; otherwise NRC 0x33. |
| SB-UDS-08 | RequestDownload shall accept only dataFormatIdentifier `0x00`, addressAndLengthFormatIdentifier `0x44`, a memoryAddress equal to a slot base allowed for this session, and a memorySize within the slot limit; it shall answer `74 20 04 02` (maxNumberOfBlockLength = 1,026 bytes, which counts the SID and the block sequence counter). |
| SB-UDS-09 | TransferData shall require the expected blockSequenceCounter (first block 0x01, wrapping from 0xFF to 0x00); a repeat of the previous counter shall be acknowledged again without reprogramming; any other counter shall give NRC 0x73. |
| SB-UDS-10 | RequestTransferExit shall answer `77` followed by the CRC-32 (big-endian) of all bytes received in the transfer. |
| SB-UDS-11 | Routine 0xFF01 checkProgrammingDependencies shall run full install verification (6.8, VERIFY_AT_INSTALL) on the downloaded slot and, on success, mark it PENDING (T1); the routine status byte shall be the reason code of 6.8.4. |
| SB-UDS-12 | Routine 0xFF00 eraseMemory shall refuse (NRC 0x22) to erase the active CONFIRMED slot unless the other slot holds a verified CONFIRMED image, and shall refuse the golden slot unless the request is for golden with security access and a GOLDEN-usage certificate follows (enforced at 0xFF01). |
| SB-UDS-13 | ECUReset 0x01 (hardReset) shall send its positive response, wait for the transmit to complete (at most 10 ms), then reset. |
| SB-UDS-14 | Before any erase or program, the bootloader shall measure VDD via VREFINT and refuse with NRC 0x93 voltageTooLow if VDD is below 2.8 V. |
| SB-REC-01 | The golden image in S11 shall be a signed image of type GOLDEN, linked at `0x080E0200`, built by repo 3 from the same code base with only telemetry heartbeat, the application-side UDS server and the update agent enabled. |
| SB-REC-02 | The golden image shall be writable only in the bootloader programming session, only with security access when that option is enabled, and only with a GOLDEN-usage certificate; in production S11 is also under WRP, so rewriting it needs the provisioning bench. |
| SB-REC-03 | The golden image shall be booted only when neither slot is bootable, and its boot shall set mode GOLDEN in the boot share so that the gateway is told the node is degraded. |
| SB-REC-04 | Recovery mode shall serve UDS on CAN and UART simultaneously, blink the red LED at 2 Hz, kick the IWDG, and never time out to a reset unless a bootable image exists and recovery was entered only by request. |
| SB-REC-05 | On entering recovery mode the bootloader shall send a banner frame (UART type 0x03) containing the bootloader version, UID, mode and entry reason. |
| SB-REC-06 | The consecutive-failure counter (RTC_BKP1R) shall be incremented at every boot whose previous run did not reach the application's "boot OK" mark (repo 3 clears it), and shall force recovery at 5. |
| SB-MEAS-01 | The bootloader shall record an event log of measurements in the boot share: entry 0 the SHA-256 of S0 and S1 (bootloader code and root keys); entry 1 the SHA-256 of a canonical encoding of the option bytes (RDP, WRP, BOR, WDG_SW); entry 2 the SHA-256 of the newest metadata record; entry 3 the image digest; entry 4 the SHA-256 of the key certificate. |
| SB-MEAS-02 | The bootloader shall compute an aggregate `agg = SHA256(agg || entry_digest)` over the entries in order, starting from 32 zero bytes, in the style of a TPM PCR extend. |
| SB-MEAS-03 | The boot share shall have the layout in 6.15.2, with a CRC-32, and the application shall expose it unchanged in DID 0xFD01. |
| SB-MEAS-04 | The bootloader shall record the boot time (reset to jump) from the DWT cycle counter in the boot share. |
| SB-MEAS-05 | The bootloader shall produce a boot report signed with a device Ed25519 key over `"TSN1-BR" || UID || nonce || agg`, where the nonce is the last value the gateway wrote to RTC_BKP2R..5R before requesting a reset. |
| SB-WDG-01 | The bootloader shall kick the IWDG before each sector erase, between SHA-256 steps of 4 KB, and in the recovery main loop, and nowhere else. |
| SB-WDG-02 | The bootloader shall measure VDD at boot and before every flash write sequence via the ADC's VREFINT channel and the factory calibration value (check RM0090 s13 and DS8626 for the VREFINT calibration address on this part; if no calibration value exists for the F407, use the typical VREFINT with a documented tolerance and a higher threshold). |
| SB-WDG-03 | The production option bytes shall select BOR level 3 (SB-PROT-06). |
| SB-MPU-01 | While the bootloader runs, the MPU shall enforce: S0 and S1 read-execute; the rest of flash read-only and execute-never; SRAM read-write and execute-never; peripherals execute-never; a 32-byte no-access guard region at the bottom of the bootloader stack; background region disabled for unprivileged access. |
| SB-MPU-02 | Stack overflow shall cause a MemManage fault whose handler resets the node and increments the consecutive-failure counter. |
| SB-SIZE-01 | `.text + .data` of the bootloader shall not exceed 30,720 bytes (2 KB margin in the 32 KB region); CI-04 fails the build otherwise. |
| SB-SIZE-02 | Bootloader RAM (data, bss, stack) shall fit in 32 KB at `0x20000000`. |
| SB-PERF-01 | Reset to jump on a NORMAL boot with a 384 KB image shall take under 400 ms (target 300 ms). |
| SB-PERF-02 | A full 384 KB update over CAN (steps 7 to 11 of 6.13.5) shall take under 60 s; over UART at 921600 baud under 30 s. |
| SB-FI-01 | The flash HAL shall drive TP_FLASHOP (PE7) high from the instruction before setting STRT (erase) or the first write (program burst) until BSY clears, in every build, so that the same binary is tested and shipped. |
| SB-FI-02 | The host simulation (`flashsim`) shall support cutting power before, during (torn: a random subset of the bits that should change actually change) and after every flash operation, and the metadata and install code shall be run exhaustively over every cut point. |
| SB-FI-03 | The Renode campaign shall reset the machine at the Nth flash operation for every N of an install-trial-confirm-commit cycle. |
| SB-FI-04 | The hardware campaign shall cut MCU VDD with the Pico-controlled MOSFET at the Nth rising edge of TP_FLASHOP plus a delay d, verify with the Pico's ADC that VDD fell below 0.3 V, restore power after 300 ms, and record the outcome. |
| SB-FI-05 | Every campaign shall assert the invariants of 6.19.3 after every cut and record the results as CSV committed under `test/fi/results/`. |
| SB-FI-06 | The campaigns shall also cover corrupted images, wrong keys, rollback attempts and transfer abuse (6.19.5). |
| SB-CMP-01 | The repo shall build MCUboot from upstream (Zephyr sysbuild, board `stm32f4_disco`, Ed25519 signatures) on the same board, with a partition layout documented in `comparison/mcuboot/`, in both swap mode and direct-xip mode. |
| SB-CMP-02 | The comparison shall measure, for this design and MCUboot under the same conditions: bootloader size, boot time to the application's first instruction (trace pin), time and number of sector erases per update, and the outcome of the FI-03 debugger-reset sweep. |
| SB-CMP-03 | The comparison results and the tables in 6.20.3 to 6.20.6 shall be published in `docs/comparison.md`. |
| SB-QA-01 | All first-party C shall be clang-formatted and all Python shall pass ruff and `mypy --strict` (CI-01). |
| SB-QA-02 | The coverage thresholds above shall gate every merge (CI-03). |
| SB-QA-03 | cppcheck with the MISRA addon and clang-tidy shall report zero unjustified findings (CI-05). |
| SB-QA-04 | The unit suite shall pass under ASan and UBSan, and every parser shall have a fuzz target (CI-06, FZ-01 to FZ-04). |
| SB-QA-05 | Every release shall ship an SPDX SBOM naming every third-party component and its hash (CI-09). |
| SB-QA-06 | The Renode suites shall run on every push (CI-10), and `tsnsign` tests including the PKCS#11 path shall run on every push (CI-11). |
