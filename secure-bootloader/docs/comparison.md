# Comparison with MCUboot, and mapping to PSA, SUIT, NIST SP 800-193 and ETSI EN 303 645 (M10)

Status of the two halves of M10:

1. The written comparison and the standards mappings (this document, sections 2 to 7) are complete.
   They are grounded in MCUboot's own design documentation and in this repository's ADRs,
   requirements and measured figures. No number from MCUboot is invented here.
2. The measured MCUboot build (SB-CMP-01, SB-CMP-02) is **not built**. It needs MCUboot's sources
   and a toolchain that are not on the shared build machine. The build is documented and scripted in
   `comparison/mcuboot/`, ready to run once the toolchain is installed; section 8 lists the exact
   packages, sources and commands. Until then every MCUboot measurement cell below reads "pending
   build", and this bootloader's own figures are the only ones filled in.

This split follows the emulator-first rule for M10 in the specification section 8a: the analysis and
the documented build layout are done now; the measurement waits on the toolchain decision (and then on
the board for the silicon timing, HIL-20).

---

## 2. Method, fixed before any number exists

The settings are fixed first so that no measurement can be tuned afterwards to flatter one side.

| Setting | This bootloader | MCUboot build |
|---|---|---|
| Board | STM32F407 Discovery (`stm32f4_disco`) | same |
| Toolchain | arm-none-eabi-gcc 13.2.1, `-Os` | Zephyr with the GNU Arm Embedded toolchain, `-Os` |
| Signature | Ed25519 (Monocypher 4.0.2) | `CONFIG_BOOT_SIGNATURE_TYPE_ED25519` |
| Hash | SHA-256 (own, FIPS 180-4) | SHA-256 (tinycrypt or Mbed TLS), SHA-512 for the Ed25519 check |
| Upgrade strategy | direct XIP A/B with trial and revert | one build with `MCUBOOT_DIRECT_XIP` plus `MCUBOOT_DIRECT_XIP_REVERT`, and a second build with `MCUBOOT_SWAP_USING_MOVE` |
| Anti-rollback | security counter, OTP floor in production | `MCUBOOT_HW_ROLLBACK_PROT` with a platform security counter where the port allows |
| Recovery | UDS over CAN and over COBS UART | serial recovery (SMP over UART), the nearest equivalent |

Measured for both, on the board (HIL-20) and, where it is meaningful, in Renode:

1. Bootloader flash size (`.text + .data`) and RAM.
2. Boot time from reset to the application's first instruction with a valid image (as LA-01).
3. Time to verify a 64 KB image.
4. Time and number of sector erases per update of a 64 KB image over UART at 115,200 baud.
5. Behaviour under a power cut at every flash operation of an update (FI-02 style), and the outcome
   of the FI-03 debugger-reset sweep.

Items 2 to 5 need silicon for this bootloader too; they are pending hardware regardless of MCUboot.
Item 1 is known for this bootloader now and pending the build for MCUboot.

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
| Footprint on this board | `.text + .data` 30,252 bytes (fw-prod), measured, see section 6 | measured at M10, pending build | not applicable on Cortex-M4 | n/a |

Three rows make predictions that a measurement would test, and they are the reason the build is worth
running even though the design comparison already favours neither on correctness:

1. **Erases per update.** ADR-01 fixes this design at three 128 KB erases, the minimum for the slot
   layout, and the FI-05 trace of a real recovery update shows exactly three (`FLASH_CR` values
   `0x00010242`, `0x0001024a`, `0x00010252`, sectors 8 to 10). MCUboot in swap-using-move erases the
   primary twice and the secondary once per swap [1], so the erase count is where swap mode should
   diverge; in direct-xip mode the two designs erase the same slot sectors and the difference moves
   to the metadata (slot trailers against a separate log, ADR-08).
2. **Boot time.** Both verify an Ed25519 signature over a hash at boot (MCUboot: SHA-512 for the
   Ed25519 check), so the dominant cost is the same work. Any difference has to be explained by
   something specific: this design does a second Ed25519 check for the key certificate (ADR-06), and
   MCUboot's figure depends on its configuration.
3. **Size.** This design's budget is tight by requirement (SB-SIZE-01, 30,720 bytes). MCUboot with
   Ed25519 has been reported at about 39 to 40 KB on an nRF52840 [17]; that is a different SoC and
   configuration, cited only to show the order of magnitude, not used as a result for this board.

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

## 6. This bootloader's measured figures, and the MCUboot column still to fill

These figures are this bootloader's own, from `docs/perf.md` (arm-none-eabi-gcc 13.2.1, `-Os`). The
MCUboot column is empty on purpose: no MCUboot build exists yet, and no number is estimated for it.

| Quantity | This bootloader | Source | MCUboot |
|---|---|---|---|
| Flash `.text + .data`, fw-prod | 30,252 bytes (30,248 text + 4 data); map-sum 30,216 at the CI gate | `docs/perf.md` | pending build |
| Flash `.text + .data`, fw-dev (UART link in) | 30,784 bytes (30,780 + 4) | `docs/perf.md` | pending build |
| RAM | painted-stack high-water mark 3,368 bytes in Renode; no total recorded | `docs/perf.md` | pending build |
| Boot time to first instruction | about 311 ms of emulated Renode time (instruction count, not cycles); silicon pending HIL-04, LA-01 | `docs/perf.md` | pending build |
| Verify a 64 KB image | not measured at that size; the Renode figure is an instruction count for a 14.6 KB image | `docs/perf.md` | pending build |
| Update time over UART at 115,200 | pending HIL-06 | `test/hil` | pending build |
| Sector erases per update | three 128 KB erases (the minimum) | ADR-01, the FI-05 trace | pending build |
| FI-03 debugger-reset sweep | pending hardware | `test/hil/test_fi_board.py` | pending build |

### 6.1 Measuring "the same way"

Both the requirement and the method ask for the MCUboot build to be measured as this bootloader is.
Neither of this bootloader's timing tests transfers to another bootloader unchanged:

- LA-01 triggers on a rising `TP_STAGE`, takes the first `TP_JUMP` edge as the jump and sums the high
  time of `TP_VERIFY`. Those trace pins (PE8 to PE10) are driven by this bootloader's HAL; an MCUboot
  build toggles none of them.
- HIL-04 reads DWT counts from a PERF line that only the `fw-hil` build prints.

So the fair boot-time comparison is the one SB-CMP-02 already names, "boot time to the application's
first instruction (trace pin)": the Zephyr comparison application toggles PE10 on its first
instruction (see `comparison/mcuboot/`), and both bootloaders are measured from reset to that edge.
That choice is recorded here before any measurement is taken.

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

## 8. The MCUboot build: what it needs, and the pending decision

The measured half of M10 is blocked on sources and a toolchain that are not a side effect of this
repo's build. `comparison/mcuboot/` holds the documented partition layout, the Kconfig fragments for
both modes and a reproducible build script. The script refuses to invent anything: if the toolchain is
absent it prints the install commands and exits.

### 8.1 Exact packages, sources and commands

Route A, Zephyr with MCUboot as a module (the route SB-CMP-01 names). On the shared machine, with no
sudo, west and the modules install into a virtual environment and a workspace under the user's home,
and the GNU Arm Embedded toolchain already present (`arm-none-eabi-gcc` 13.2.1) is used instead of the
Zephyr SDK:

```
# 1. west into a venv (no apt needed)
python3 -m venv ~/zephyr-venv && . ~/zephyr-venv/bin/activate && pip install west

# 2. the Zephyr workspace and modules (network fetch, several hundred MB)
west init ~/zephyrproject && cd ~/zephyrproject && west update
west zephyr-export
pip install -r ~/zephyrproject/zephyr/scripts/requirements.txt

# 3. use the existing GNU Arm Embedded toolchain rather than the Zephyr SDK
export ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb
export GNUARMEMB_TOOLCHAIN_PATH=/usr   # arm-none-eabi-gcc is in /usr/bin

# 4. build MCUboot for the board in both modes (see comparison/mcuboot/build.sh)
bash ~/embedded/secure-bootloader/comparison/mcuboot/build.sh
```

If the Zephyr SDK is preferred over the GNU Arm Embedded toolchain it is a separate download (about
1 GB for the arm-zephyr-eabi target) under `~/zephyr-sdk`; the machine's cmake package registry already
points at `~/zephyr-sdk-1.0.1`, but that directory does not exist, so the SDK is not installed.

Route B, a bare-metal port of MCUboot's `bootutil` with Mbed TLS: less to install, more to write, and
open to the objection that a hand-written port is not the MCUboot that products deploy. Not recommended
unless Route A is refused.

### 8.2 The decision for the coordinating session

| Option | What happens here | Cost |
|---|---|---|
| Install Route A on the shared machine | `comparison/mcuboot/build.sh` builds both modes; HIL-20 has an ELF to flash; section 6 fills in | the largest install (several hundred MB fetch), on a machine four repos share |
| Allow Route B (bare-metal `bootutil`) | the port is written in this repo; a SHA-512 backend chosen | more code; a weaker claim to be "MCUboot as deployed" |
| Close M10 as the design comparison above | sections 3 to 7 are the result; SB-CMP-01 and SB-CMP-02 recorded as not met, with the reason | no install; the size, boot-time and erase claims stay unmeasured against MCUboot |

The production tag (M12) lists the comparison as one of its preconditions, so the decision is on the
path to v1.0.0. Nothing here changes a shared contract (image format, keys, UDS); the comparison
layout in `comparison/mcuboot/` is for MCUboot only and is not the product flash map.
</content>
