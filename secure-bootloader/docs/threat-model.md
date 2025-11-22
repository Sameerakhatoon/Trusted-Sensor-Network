# Threat model

Version 0.2, reviewed at each milestone. Method: STRIDE (Spoofing, Tampering, Repudiation,
Information disclosure, Denial of service, Elevation of privilege) applied per trust boundary,
with threat names cross-referenced to the SUIT information model where they match
(RFC 9124 section 4.2).

## 1. Assets

| ID | Asset | Property |
|---|---|---|
| AS-1 | Bootloader code and constants in S0 and S1, including the three root public keys | integrity, availability |
| AS-2 | Application images in slots A and B, golden image in S11 | integrity, authenticity, freshness |
| AS-3 | Boot metadata (S2, S3), the CONFIG record and the OTP floors | integrity, monotonicity |
| AS-4 | Root and image-signing private keys (never on the device) | confidentiality |
| AS-5 | Device identity: 96-bit UID, node number, optional attestation key | integrity; confidentiality of the key |
| AS-6 | A bootable image always exists | availability |
| AS-7 | Firmware intellectual property | not protected (non-goal NG-2) |
| AS-8 | Boot measurements (boot share, DID 0xFD01) | integrity |

## 2. Attackers

| ID | Attacker | Capability |
|---|---|---|
| AT-1 | Rogue node or laptop on the CAN bus | inject and sniff any frame; no keys |
| AT-2 | Compromised gateway | full UDS access to every node; no signing keys |
| AT-3 | Casual physical attacker | minutes with the board, UART, SWD, BOOT0, an ST-LINK |
| AT-4 | Compromised application (a memory-safety bug in a genuinely signed image) | arbitrary privileged code after the jump, every peripheral |
| AT-5 | Supply-chain or insider attacker | build machine or CI, not the offline roots |
| AT-6 | The environment | power loss and brown-out at any instant, wear, bit rot |
| AT-7 | Laboratory attacker | glitching, decapsulation, side channels (out of scope, awareness only) |

## 3. Trust boundaries

```
 [TB-1] offline roots | [TB-2] signing key / HSM | CI build ==bundle==> [TB-3] gateway
                                                                          |
                                                CAN bus [TB-4]: ISO-TP, UDS parser
                                                                          |
 SWD / UART / BOOT0 [TB-5] ---------------------> node: bootloader (trusted, immutable)
                                                            | [TB-6] jump: privilege is NOT dropped
                                                            v
                                                    application (trusted only as far as it is signed)
```

TB-6 is the weakest boundary. A Cortex-M4 has no TrustZone, and the application runs privileged,
so the bootloader cannot hide secrets or hardware from it. Whatever must survive AT-4 relies on
one-way hardware behaviour (OTP, WRP frozen by RDP2, the option-byte lock until reset) or on the
next boot's verification.

## 4. STRIDE table

| ID | STRIDE | Threat (SUIT) | TB | Mitigation | Requirements | Residual risk | Tests |
|---|---|---|---|---|---|---|---|
| TH-01 | S | Image signed by an attacker key (THREAT.IMG.NON_AUTH) | 3, 4 | Ed25519 chain from a compiled-in root, key usage bits | SB-CRY-01..05, SB-KEY-01..04 | root compromise (TH-13) | UT-07, FI-07 |
| TH-02 | T | Modified payload or header | 4 | SHA-256 over header, payload, protected TLVs before the signature | SB-IMG-05, SB-CRY-02 | none known | UT-07, TOOL-02 |
| TH-03 | T | Old genuine image with a known bug (THREAT.IMG.EXPIRED) | 4 | security counter against the floor; floor raised only at commit; OTP floor in prod | SB-CTR-01..07 | dev profile: flash floor erasable by AT-4 | UT-16, EM-06 |
| TH-04 | T | Image for other hardware (THREAT.IMG.INCOMPATIBLE) | 4 | HW_ID TLV against the board ID, revision and the flash size register | SB-IMG-08 | none | UT-07 |
| TH-05 | T | Image in the wrong slot (THREAT.IMG.LOCATION) | 4 | load address and slot ID in the signed header | SB-IMG-07 | none | UT-07, EM-04 |
| TH-06 | T | Data hidden after the signed area (THREAT.IMG.EXTRA) | 4 | blank-tail check at install; slot erased before download | SB-IMG-11 | AT-4 can write the tail after install; it never runs | UT-07, FI-12 |
| TH-07 | T | Malformed header or TLV (THREAT.IMG.FORMAT) | 4 | bounds-checked parser, fuzzed with ASan and UBSan; MPU makes SRAM execute-never | SB-IMG-03, SB-MPU-01 | unknown parser bugs in immutable code | UT-04, FZ-01 |
| TH-08 | T | Malformed ISO-TP, COBS or UDS PDU | 4, 5 | length checks before every copy, fixed buffers, fuzzing | SB-ISO-04, SB-UART-03, SB-UDS-03 | as TH-07 | FZ-02..04 |
| TH-09 | T | AT-4 rewrites bootloader sectors | 6 | WRP on S0, S1; option bytes locked until reset before the jump; RDP2 freezes WRP | SB-PROT-02, -04 | AT-4 can still erase S2, S3 and the slots | HIL-12 |
| TH-10 | T | AT-4 erases S2/S3 to reset the counter | 6 | OTP floor in prod; tamper flag when OTP is ahead of flash | SB-CTR-05, -06 | accepted in dev | UT-19, UT-36 |
| TH-11 | T | Power loss corrupts metadata or a slot (AT-6) | n/a | log-structured records, CRC last, install never touches the running slot, FI campaign | SB-META-01..09, SB-FI-01..06 | weak bits after a cut (no ECC) | UT-12, FI-01, FI-02 |
| TH-12 | S | Leaked image-signing key (THREAT.KEY.EXPOSURE) | 2 | key serial floor, HSM, one key per release train | SB-KEY-05, -06 | nodes that never update keep accepting old signatures | UT-08 |
| TH-13 | S | Leaked root key | 1 | three roots; a higher-index root revokes lower ones | SB-KEY-07 | all three leaked: physical replacement | UT-08 |
| TH-14 | R | Node misreports what it booted | 4 | measured-boot log and boot share | SB-MEAS-01..05 | without a protected key AT-4 can forge the report | UT-43, EM-12 |
| TH-15 | I | Readout over SWD or the ROM bootloader | 5 | RDP1 (RM0090 s3.7.3) | SB-PROT-01 | glitch attacks on RDP (AT-7) | HIL-14 |
| TH-16 | I | Secrets left in RAM after the jump | 6 | the bootloader holds no secrets; RAM scrubbed except the boot share | SB-HO-05 | none | EM-02 |
| TH-17 | D | Both slots erased by AT-1 or AT-2 | 4 | refusal to erase the last valid confirmed slot; optional SecurityAccess; golden under WRP | SB-UDS-12, SB-REC-02 | a compromised gateway can hold a node in programming mode | UT-26, FI-14 |
| TH-18 | D | Boot loop on a bad but signed image | n/a | trial attempt limit, IWDG, rollback, golden, recovery | SB-BOOT-04..08 | none | UT-32, EM-13 |
| TH-19 | D | CAN bus flooding | 4 | none at protocol level; recovery over UART | n/a | accepted | FI-15 |
| TH-20 | E | Glitch past the signature check (AT-7) | n/a | FIH: non-boolean results, control-flow counter, double compare with random delay | SB-CRY-07 | a lab attacker will succeed | UT-42, CI-07 |
| TH-21 | E | BOOT0 and the ROM bootloader | 5 | RDP1 blocks flash reads; regression to RDP0 mass-erases (detectable); RDP2 disables system-memory boot | SB-PROT-01 | replacement at RDP1 is detectable, not preventable | HIL-14 |
| TH-22 | T | Tampered build before signing (AT-5) | 2 | reproducible builds, sign only tagged CI artifacts that match a local rebuild, SBOM | SB-TOOL-08 | insider with CI and HSM access | CI-08, TOOL-06 |
| TH-23 | S | Weak public key reaches the verifier (small-order or mixed-order Ed25519 key) | 1, 2 | the verifier rejects non-canonical and small-order keys; `tsnsign cert` refuses keys that are not of prime order; keys only come from compiled-in roots or root-signed certificates | SB-CRY-03, SB-KEY-02 | mixed-order keys pass Monocypher's cofactored check (see section 6) | UT-06, TOOL-01 |

## 5. Out of scope

1. Physical glitching, decapsulation, UV and side channels (AT-7). Published work glitches the RDP
   check on STM32 parts (SEC Consult's SECGlitcher series; a CanSecWest 2024 talk on an RDP2 to RDP1
   to RDP0 chain; Fraunhofer AISEC on STM32F parts). This project claims neither resistance nor a
   general RDP2 break on the F4.
2. Firmware confidentiality (NG-2).
3. Bus flooding (TH-19).
4. Bugs in the immutable stage itself, beyond the testing in the verification plan.
5. The gateway's own boot chain (repo 4).

## 6. Findings recorded during the build

| Date | Finding | Effect | Decision |
|---|---|---|---|
|  | Monocypher 4.0.2 accepts 30 vectors of the current Wycheproof `ed25519_test.json` that Wycheproof marks invalid: tcId 151 (R with y = 1 and the x sign bit set), 152 to 159 (small-order public keys), 160 to 180 (mixed-order public keys). Found by UT-06. | A small-order key lets anyone forge; the others allow malleability. | `ed25519_port.c` rejects non-canonical encodings, the negative-zero x and the seven small-order points before Monocypher runs (TH-23). Mixed-order keys still pass because Monocypher's equation is cofactored, `[8](sB - R - hA) = O`, by design. Keys never come from the attacker, and `tsnsign cert` refuses them. UT-06 pins the 21 remaining vectors. |

## 7. Hardware limits that shape the model

1. No TrustZone or SAU: TF-M targets Armv8-M (M23, M33, M55) and is not an option on this part.
2. No PCROP on the F405/407 (RM0090 s3.7.5: F42x and F43x only); AN4701 does not apply.
3. WRP and RDP can be changed by any code from flash at RDP0 or RDP1, because the option keys are
   public (OPTKEY1 0x08192A3B, OPTKEY2 0x4C5D6E7F, RM0090 s3.9.4). Only RDP2 freezes them.
4. No ECC on the main flash array: marginal bits after an interrupted program are not reported.
5. No isolated key storage: any device key in flash or OTP is readable by the application.
6. `DBGMCU_IDCODE` can read as zero without a debugger (check ES0182); the hardware ID uses the
   flash size register instead.
