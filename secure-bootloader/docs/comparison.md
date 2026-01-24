# Comparison with MCUboot, and mapping to PSA, SUIT, NIST SP 800-193 and ETSI EN 303 645 (M10)

Status of the two halves of M10:

1. The written comparison and the standards mappings (this document, sections 2 to 7) are complete.
   They are grounded in MCUboot's own design documentation and in this repository's ADRs,
   requirements and measured figures. No number from MCUboot is invented here.
2. The measured MCUboot build (SB-CMP-01, SB-CMP-02) is **built and measured** in both modes.
   MCUboot v2.1.0 comes from a Zephyr v3.7.0 workspace (sysbuild, board `stm32f4_disco`, Ed25519)
   compiled with the same arm-none-eabi-gcc 13.2.1 as this bootloader; `comparison/mcuboot/build.sh`
   builds it and `comparison/mcuboot/measure.sh` measures both bootloaders the same way in Renode.
   Section 6 holds the numbers, each with its source; section 8 says how they were produced.

What is still open is what needs silicon for both bootloaders alike: boot time in milliseconds with
flash wait states, update time over a real UART, and the FI-03 debugger-reset sweep (HIL-20). Those
cells say so, with the reason, in both columns.

---

## 2. Method, fixed before any number exists

The settings are fixed first so that no measurement can be tuned afterwards to flatter one side.

| Setting | This bootloader | MCUboot build |
|---|---|---|
| Board | STM32F407 Discovery (`stm32f4_disco`) | same |
| Toolchain | arm-none-eabi-gcc 13.2.1, `-Os` | Zephyr v3.7.0 with the same arm-none-eabi-gcc 13.2.1 (`ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb`), `-Os` |
| Signature | Ed25519 (Monocypher 4.0.2) | `CONFIG_BOOT_SIGNATURE_TYPE_ED25519` with `CONFIG_BOOT_ED25519_TINYCRYPT` |
| Hash | SHA-256 (own, FIPS 180-4) | SHA-256 (tinycrypt), SHA-512 for the Ed25519 check |
| Upgrade strategy | direct XIP A/B with trial and revert | one build with `MCUBOOT_DIRECT_XIP` plus `MCUBOOT_DIRECT_XIP_REVERT`, and a second build with `MCUBOOT_SWAP_USING_MOVE` |
| Anti-rollback | security counter, OTP floor in production | swap-move: `CONFIG_MCUBOOT_DOWNGRADE_PREVENTION` with `..._SECURITY_COUNTER`; direct-XIP: none, MCUboot v2.1 offers no downgrade prevention in that mode (the option `MCUBOOT_HW_ROLLBACK_PROT` named in the first draft of this table does not exist in this version's Kconfig) |
| Recovery | UDS over CAN and over COBS UART | serial recovery (SMP over UART), the nearest equivalent |

Measured for both, on the board (HIL-20) and, where it is meaningful, in Renode:

1. Bootloader flash size (`.text + .data`) and RAM.
2. Boot time from reset to the application's first instruction with a valid image (as LA-01).
3. Time to verify a 64 KB image.
4. Time and number of sector erases per update of a 64 KB image over UART at 115,200 baud.
5. Behaviour under a power cut at every flash operation of an update (FI-02 style), and the outcome
   of the FI-03 debugger-reset sweep.

Item 1 is measured from the ELFs. Items 2 and 3 are measured in Renode as instruction counts for both
bootloaders (section 6.1 says why that is the fair Renode quantity); their silicon timing is HIL-20's.
The erase half of item 4 is measured in Renode at the flash controller; the UART time needs the board.
Item 5 is measured for this bootloader (FI-02, FI-05) and not run for MCUboot (section 6).

---

## 3. Design comparison (spec 6.20.3)

The MCUboot column states what MCUboot's design documentation and this project's chapter 11 describe,
with no measured number in it. References in brackets are the specification's reference list.

| Aspect | This design (TSN1) | MCUboot | TF-M / PSA | SUIT (RFC 9019, 9124) |
|---|---|---|---|---|
| Root of trust | immutable 32 KB first stage under WRP and RDP1; roots compiled in | usually the immutable stage; keys compiled in or a key-hash TLV [1] | PSA RoT in the secure processing environment, needs Armv8-M TrustZone or a dual-core part [3][48] | architecture and information model, not an implementation [5][6] |
| Image format | fixed 512-byte header, protected and unprotected TLVs, critical bit | 32-byte header, protected and unprotected TLVs [1] | uses MCUboot images (BL2) | CBOR manifest, separate from the payload [35] |
| Signature | Ed25519 through a two-level chain (root, key certificate) | ECDSA P-256 default; RSA and Ed25519 selectable [1] | as MCUboot for BL2 | COSE signatures in the manifest |
| Key rotation and revocation | three roots with ordered revocation, key serial floor, OTP-backed | multiple keys, key hash; no built-in revocation [1] | PSA lifecycle, provisioning | REQ.SEC.KEY.ROTATION (delegation) [6] |
| Update strategy | direct-XIP, two builds | overwrite, swap (scratch, move, offset), direct-xip, RAM load [1] | MCUboot | any; the manifest describes it |
| Rollback | trial with attempt limit plus app confirm; IWDG | test and permanent swaps, revert unless confirmed [1] | MCUboot | not specified |
| Anti-rollback | security counter in a protected TLV, flash floor plus OTP floor | security counter TLV with a platform NV counter (`security_cnt.h`) [1] | NV counters in the PSA RoT | REQ.SEC.SEQUENCE monotonic sequence number [6] |
| Power-fail safety | log-structured metadata; install never touches the running slot; four-level FI campaign | swap status in trailers, resumable swap | MCUboot | not specified |
| Recovery | golden image plus recovery mode with UDS on CAN and UART | serial recovery (SMP over UART/USB) | platform specific | not specified |
| Measured boot | event log, aggregate, boot share; signed report a stretch goal | `MCUBOOT_MEASURED_BOOT` boot record TLV and shared data area [1] | initial attestation service | REQ.SEC.REPORTING [6] |
| Transport | UDS over ISO-TP and COBS UART | SMP (mcumgr) | n/a | transport agnostic |
| Fault-injection hardening | FIH-style checks (`lib/fih`, spec 6.8.5) | FIH profiles (`fault_injection_hardening.h`) [30] | inherits MCUboot | n/a |
| Footprint on this board | `.text + .data` 30,252 bytes (fw-prod), see section 6 | 35,334 bytes direct-XIP, 39,670 swap-move, see section 6 | not applicable on Cortex-M4 | n/a |

Three rows made predictions that the measurement then tested. The predictions are kept as written
before the build; the outcome follows each one.

1. **Erases per update.** ADR-01 fixes this design at three 128 KB erases, the minimum for the slot
   layout, and the FI-05 trace of a real recovery update shows exactly three (`FLASH_CR` values
   `0x00010242`, `0x0001024a`, `0x00010252`, sectors 8 to 10). MCUboot in swap-using-move erases the
   primary twice and the secondary once per swap [1], so the erase count is where swap mode should
   diverge; in direct-xip mode the two designs erase the same slot sectors and the difference moves
   to the metadata (slot trailers against a separate log, ADR-08).
   **Outcome:** swap-move erased five 128 KB sectors for one upgrade (sectors 8, 11, 6, 5, 9 in that
   order), against this design's three. MCUboot's direct-XIP bootloader erased nothing at boot; the
   erases of the secondary slot belong to whatever writes it.
2. **Boot time.** Both verify an Ed25519 signature over a hash at boot (MCUboot: SHA-512 for the
   Ed25519 check), so the dominant cost is the same work. Any difference has to be explained by
   something specific: this design does a second Ed25519 check for the key certificate (ADR-06), and
   MCUboot's figure depends on its configuration.
   **Outcome:** MCUboot boots in fewer instructions (2.79 million against 7.12 million for a small
   image), and the gap is explained by two things this design does on purpose: it hashes the 32 KB
   first stage for measured boot on every boot, and it checks two Ed25519 signatures (certificate and
   image) where MCUboot checks one. Per byte of image, this design's hash is cheaper (65 instructions
   against 76). Section 6.2 works through it.
3. **Size.** This design's budget is tight by requirement (SB-SIZE-01, 30,720 bytes). MCUboot with
   Ed25519 has been reported at about 39 to 40 KB on an nRF52840 [17]; that is a different SoC and
   configuration, cited only to show the order of magnitude, not used as a result for this board.
   **Outcome:** on this board MCUboot is 35,334 bytes in direct-XIP and 39,670 in swap-move, so the
   reported order of magnitude holds; neither fits this design's 32 KB first stage.

---

## 4. SUIT requirements coverage (RFC 9124, spec 6.20.4)

| SUIT requirement | Covered by | Gap |
|---|---|---|
| REQ.SEC.SEQUENCE | SEC_COUNTER and the flash and OTP floors | none |
| REQ.SEC.COMPATIBLE, REQ.SEC.AUTH.COMPATIBILITY | HW_ID TLV inside the signed area | no vendor and class UUIDs; a board ID is enough for one product |
| REQ.SEC.EXP | not supported (no trusted time) | stated; counter floors are the substitute |
| REQ.SEC.AUTHENTIC | Ed25519 chain | none |
| REQ.SEC.AUTH.IMG_TYPE | `image_type` in the hashed header plus key usage | none |
| REQ.SEC.AUTH.IMG_LOC | `load_addr` and `slot_id` checked | none |
| REQ.SEC.AUTH.EXEC | verification on every boot (ADR-11) | none |
| REQ.SEC.AUTH.PRECURSOR | not applicable (no deltas) | n/a |
| REQ.SEC.IMG.CONFIDENTIALITY | not supported (NG-2) | stated |
| REQ.SEC.IMG.COMPLETE_DIGEST | digest covers header and payload; slot tail blank check at install | tail only checked at install |
| REQ.SEC.REPORTING | DIDs 0xFD00 to 0xFD03 | report signing is a stretch goal |
| REQ.SEC.KEY.PROTECTION | offline roots, HSM for image keys | process, not code |
| REQ.SEC.KEY.ROTATION | key certificates and floors | none |
| REQ.SEC.MFST.CONST | verify in place in flash, no copy between verify and use | none |

---

## 5. NIST SP 800-193 mapping (spec 6.20.5)

NIST SP 800-193 organises platform firmware resiliency into protection, detection and recovery, built
on roots of trust for update, detection and recovery [26].

| 800-193 function | Guideline intent | This design |
|---|---|---|
| Protection: root of trust for update | only authenticated updates are applied | chain verification at routine 0xFF01 and at every boot; the application never writes floors or the active slot |
| Protection: authenticated update mechanism | signature with an approved algorithm | Ed25519 (RFC 8032), SHA-256 |
| Protection: rollback protection | prevent installing older, vulnerable firmware | security counter, flash and OTP floors |
| Protection: protection of the RoT and critical data | immutable RoT; critical data writable only by authorised code | WRP on S0, S1 (permanent at RDP2), option-byte lock until reset; metadata writes limited by API, floors only by the bootloader (weakness: AT-4 can erase metadata; the OTP floor mitigates) |
| Detection: root of trust for detection | verify firmware integrity before execution | full verification every boot; protection-state check (SB-PROT-05) |
| Detection: detect corruption of critical data | | CRC and sequence number on metadata, OTP tamper flag |
| Recovery: root of trust for recovery | restore a known-good image automatically | trial rollback, the other slot, the golden image, recovery mode |
| Recovery: recovery of critical data | | metadata falls back to the previous valid record; OTP repair |

---

## 6. Measured figures for both bootloaders

All figures are from builds with arm-none-eabi-gcc 13.2.1 at `-Os`. Sizes are `arm-none-eabi-size`
of the ELF. Boot figures are Renode 1.17 instruction counts from `comparison/mcuboot/measure.sh`
(results in `build/mcuboot/renode/results.txt`, test suite `comparison/mcuboot/renode/cmp_boot.robot`),
counted from the bootloader's `Reset_Handler` to the application's entry, which is the instruction
SB-CMP-02's trace pin would mark. This bootloader is measured as `build/fw-measure`, the dev profile
with the 200 ms boot-catch window compiled out (`TSN_BOOT_CATCH_MS=0`), because that busy wait is a
development aid and not boot work; MCUboot's builds have no such window. Small images are the
comparison applications themselves (13,860-byte TSN1 payload, 18,250-byte MCUboot image); the 64 KB
images pad the same applications to a 65,536-byte payload.

| Quantity | This bootloader | MCUboot direct-XIP | MCUboot swap-move | Source |
|---|---|---|---|---|
| Flash `.text + .data` | 30,252 bytes (fw-prod: 30,248 + 4); 30,784 fw-dev | 35,334 bytes (34,544 + 790) | 39,670 bytes (38,880 + 790) | `size`; `build/mcuboot/<mode>/mcuboot.size.txt`; `docs/perf.md` |
| RAM reserved at link time, stacks included | 14,148 bytes: 5,956 `.data + .bss` (fw-prod) plus the 8 KB main stack in CCM (`__stack_size`) | 14,741 bytes `.data + .bss` (includes the 10 KB `MAIN_STACK_SIZE`) | 17,805 bytes `.data + .bss` | `size`, `nm` |
| RAM actually used | painted-stack high-water 3,368 bytes | not measured (no stack painting in this build) | not measured | `docs/perf.md` |
| Boot, small image, first boot | 7,124,329 instructions | 2,785,467 | 2,812,304 | `results.txt` |
| Boot, small image, second boot | 7,487,349 | 2,784,633 | 2,812,304 | `results.txt` |
| Boot, 64 KB image, first boot | 10,502,812 | 6,400,934 | not run (same verify path as direct-XIP) | `results.txt` |
| Verify cost per image byte (derived) | 65 instructions per byte | 76 instructions per byte | as direct-XIP | difference of the two image sizes, section 6.2 |
| Boot time in milliseconds on silicon | pending hardware (HIL-04, LA-01): Renode has no wait states or ART cache | pending hardware (HIL-20), same reason | pending hardware (HIL-20) | `docs/emulator-vs-hardware.md` |
| Sector erases per update | three 128 KB erases, by the install routine (0xFF01), none at boot | none by the bootloader; the writer of slot1 erases what it writes | five 128 KB erases at boot: sectors 8, 11, 6, 5, 9 | ADR-01 and the FI-05 trace; `build/mcuboot/renode/sm_upgrade.flash` |
| Boot that applies an update | an ordinary boot of the new slot (trial record only) | an ordinary boot of the newer slot | 120,721,397 instructions, 43 times its normal boot: the swap copies sectors one byte at a time | `results.txt` |
| Update time, 64 KB over UART at 115,200 | pending hardware (HIL-06): needs a real UART | pending hardware (HIL-20): MCUboot's SMP serial recovery is not in this build | pending hardware (HIL-20) | `test/hil` |
| Power cut at every flash operation of an update | zero FAIL in Renode (FI-02, FI-05) | not run | not run | chapters 21, 22 of the book; section 6.3 |
| FI-03 debugger-reset sweep | pending hardware: needs a debugger reset on silicon | pending hardware, same reason | pending hardware | `test/hil/test_fi_board.py` |

### 6.1 Measuring "the same way"

In Renode, "the same way" is an execution hook on each bootloader's `Reset_Handler` and one on the
application's entry (the word at offset 0x204 of either image format, both with 0x200-byte headers),
reading Renode's executed-instruction counter at each. Neither bootloader is modified for it, and the
same test, `cmp_boot.robot`, runs both on the same platform description and flash-controller model.

On the board, both the requirement and the method ask for the MCUboot build to be measured as this
bootloader is. Neither of this bootloader's timing tests transfers to another bootloader unchanged:

- LA-01 triggers on a rising `TP_STAGE`, takes the first `TP_JUMP` edge as the jump and sums the high
  time of `TP_VERIFY`. Those trace pins (PE8 to PE10) are driven by this bootloader's HAL; an MCUboot
  build toggles none of them.
- HIL-04 reads DWT counts from a PERF line that only the `fw-hil` build prints.

So the fair boot-time comparison is the one SB-CMP-02 already names, "boot time to the application's
first instruction (trace pin)": the Zephyr comparison application toggles PE10 on its first
instruction (see `comparison/mcuboot/`), and both bootloaders are measured from reset to that edge.
That choice was recorded here before any measurement was taken, and HIL-20 keeps it for the silicon
figures.

### 6.2 What the boot numbers say

Two image sizes per bootloader separate the cost per byte from the fixed cost. This bootloader goes
from 7,124,329 instructions for a 13,860-byte payload to 10,502,812 for 65,536 bytes: 3,378,483 more
for 51,676 more bytes, 65 instructions per byte. MCUboot goes from 2,785,467 for 18,250 bytes to
6,400,934 for 65,536: 3,615,467 more for 47,286 more bytes, 76 per byte. So the hash over the image is
slightly cheaper here, and the whole difference is in the fixed part: about 6.2 million instructions
here against about 1.4 million for MCUboot.

Two choices in this design account for that, both visible in the code and both deliberate:

- Measured boot hashes the 32 KB first stage on every boot (`boot/boot_main.c`, `measure_region` over
  `TSN_BL_SIZE`). At 65 instructions per byte that is about 2.1 million instructions. MCUboot's
  measured boot was not enabled in this build.
- The chain checks two Ed25519 signatures, the key certificate and the image (ADR-06), where MCUboot
  checks one. The remaining 2.7 million or so is consistent with one extra Ed25519 verification.

The second boot costs this bootloader about 363,000 more instructions than the first (not broken
down further here; the second boot reads the records the first one wrote); MCUboot's two boots are
within 1,000 instructions of each other. As a lower bound only, at 168 MHz and one instruction per cycle, 7.12 million instructions are 42 ms and
2.79 million are 17 ms; silicon adds flash wait states, which is why the millisecond figure is HIL-20's.

### 6.3 What was not measured, and why

- **MCUboot under power cuts.** This bootloader's FI-02 and FI-05 campaigns use hooks built around its
  own log records. An equivalent campaign for MCUboot's swap status in the slot trailers needs its
  own cut points and its own oracle; it is a campaign in its own right and was not run.
- **MCUboot swap-move with the 64 KB image.** Swap-move moves one sector per sector the image uses.
  The 18,250-byte and the 65,536-byte images each fit in one 128 KB sector, so the erase count follows
  from the measured run, but that is derived, not measured.
- **Everything in milliseconds**, for the reason in the table: Renode counts instructions.

---

## 7. ETSI EN 303 645 and PSA Certified Level 1 (spec 6.20.6)

### 7.1 ETSI EN 303 645 update provisions

Wording paraphrased from the standard's provision list as summarised by Zephyr's security
documentation [31][32]; the standard's own text is not reproduced.

| Provision | Modal | This design |
|---|---|---|
| 5.3-1 software components securely updatable | should | application and golden image updatable; the first stage deliberately not (NG-1, justified in ADR-02) |
| 5.3-2 secure update mechanism (non-constrained devices) | shall | spec sections 6.7 to 6.13 |
| 5.3-7 best-practice cryptography for updates | shall | Ed25519, SHA-256, audited library |
| 5.3-9 verify authenticity and integrity of updates | should | at install and at every boot |
| 5.3-10 network updates verified via a trust relationship | shall | root keys compiled into the immutable stage; the gateway also verifies |
| 5.4-1 sensitive security parameters stored securely | shall | no secrets on the node in the base design; honest limit for the stretch attestation key |
| 5.6-4 debug interfaces disabled | shall | RDP1 blocks flash access through SWD; RDP2 disables SWD on the burn board |
| 5.7-1 secure boot | should | this repo |

### 7.2 PSA Certified Level 1 self-assessment

PSA Certified Level 1 is a questionnaire against a baseline of security goals [4][47]. The design
answers the secure-boot and secure-update questions; the "no" answers are the limits of a Cortex-M4
without TrustZone, stated rather than hidden. This is a self-assessment, not a certification.

| Level 1 goal | Answer | Explanation |
|---|---|---|
| Unique identification of the device | partial | the 96-bit factory UID (0x1FFF7A10) is readable and used in HW_ID; it is not a protected identity, and there is no attestation key in the base design |
| Secure boot: only authorised firmware runs | yes | Ed25519 chain from a compiled-in root, verified on every boot (ADR-11) |
| Secure update: authenticity and integrity | yes | signed images, verified at install and at every boot |
| Anti-rollback with an increment-only counter | yes | SEC_COUNTER plus floors; the OTP floor cannot be erased by the application |
| Secure storage of critical security parameters | no | the F407 has no PCROP, no isolated key store and no flash ECC (spec 4.1, 6.1.6); any key in flash is readable by the application after the jump (NG-2) |
| Isolation of trusted from untrusted code | no | no TrustZone on the Cortex-M4; after the jump the application is as privileged as the bootloader (threat model TB-6). The MPU narrows a parser bug's blast radius while the bootloader runs, but does not isolate a running application |
| Attestation of device state | partial | measured boot records five events and hands them to the application in the boot share; without a protected key AT-4 can forge the report (TH-14) |
| Secure lifecycle and provisioning | no | no secure provisioning path on this part; OTP floors and RDP are the one-way state available |
| Non-default, per-device credentials | n/a in the base design | no device secret is provisioned; the stretch ATECC608B would add one |

The honest summary: the design meets the secure-boot, secure-update and anti-rollback goals of Level 1
on the merits, and cannot meet the isolation, secure-storage and lifecycle goals because the silicon
has no TrustZone, no PCROP and no isolated key store. Every "no" above is a hardware limit named in the
threat model and the non-goals, not an implementation gap.

---

## 8. The MCUboot build: how it was built and measured

The measured half of M10 was first blocked on sources and a toolchain that are not a side effect of
this repo's build. It was unblocked on the shared machine without sudo and without a new compiler:
a Zephyr v3.7.0 workspace in `~/zephyrproject` with west in `~/zephyr-venv`, and the GNU Arm Embedded
toolchain already installed (`arm-none-eabi-gcc` 13.2.1 in `/usr/bin`) in place of the Zephyr SDK.
Using the same compiler as this bootloader also removes one variable from the size comparison. The
Zephyr SDK was not downloaded.

### 8.1 Exact packages, sources and commands

```
# 1. west into a venv (no apt needed)
python3 -m venv ~/zephyr-venv && . ~/zephyr-venv/bin/activate && pip install west

# 2. the Zephyr v3.7.0 workspace and modules (network fetch, several hundred MB)
west init -m https://github.com/zephyrproject-rtos/zephyr --mr v3.7.0 ~/zephyrproject
cd ~/zephyrproject && west update && west zephyr-export
pip install -r ~/zephyrproject/zephyr/scripts/requirements.txt

# 3. the existing GNU Arm Embedded toolchain rather than the Zephyr SDK
export ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb
export GNUARMEMB_TOOLCHAIN_PATH=/usr

# 4. MCUboot in both modes, then the measurements (both scripts in comparison/mcuboot/)
bash ~/embedded/secure-bootloader/comparison/mcuboot/build.sh
bash ~/embedded/secure-bootloader/comparison/mcuboot/measure.sh
```

`build.sh` writes `build/mcuboot/direct-xip/` and `build/mcuboot/swap-move/`, each a sysbuild of
MCUboot (v2.1.0 as pinned by Zephyr v3.7.0) and the comparison application, with a
`mcuboot.size.txt`. `measure.sh` builds `build/fw-measure` (this bootloader without the boot-catch
window), signs the MCUboot images with `imgtool` and MCUboot's development Ed25519 key, signs a 64 KB
TSN1 image with this repo's development key, and runs `comparison/mcuboot/renode/cmp_boot.robot`.

### 8.2 What it took

The build layout written before the toolchain existed did not build on first contact. What broke,
in order, so that a reader repeating it knows what to expect:

| Symptom | Cause | Fix |
|---|---|---|
| `dtc` syntax errors in every overlay | a stray `</content>` line at the end of 12 files in `comparison/mcuboot/` | removed |
| devicetree: undefined node label `boot_partition` | the overlays deleted partitions that `stm32f4_disco` does not define | the overlays only add partitions; MCUboot gets its overlay through `mcuboot_EXTRA_DTC_OVERLAY_FILE`, and the application gets a second overlay choosing `slot0_partition` as its code partition |
| Kconfig: undefined symbol `BOOT_HW_ROLLBACK_PROT` | the option does not exist in MCUboot v2.1 | swap-move uses `MCUBOOT_DOWNGRADE_PREVENTION` with the security counter; direct-XIP has none, which section 2 now states |
| this bootloader's boot counted at about 27 million instructions | the dev build's 200 ms boot-catch busy wait | `build/fw-measure` with `TSN_BOOT_CATCH_MS=0` (a guarded default in `boot/boot_cfg.h`) |
| the "64 KB" TSN1 image came out at 14,632 bytes | `tsnsign` trims trailing 0xFF as erased flash | the measurement pads with 0x5A |
| the swap-move upgrade never finished, even in two hours | the FLASH_CR hook ran `sys.path.insert` on every call; MCUboot writes FLASH_CR twice per programmed byte, so the list grew without bound and every write got slower | insert the path once; the upgrade now takes about 90 seconds of wall time |

The last row is the instructive one: the measurement tooling, not either bootloader, was the slow
part, and the symptom (four erases and then apparently nothing) looked exactly like a hung bootloader.
