# TSN1 image format, boot state store and boot share

Normative contract, format version 1 (`hdr_version` 1, record version 1, boot share version 1).
Owned by this repo; consumed by repo 3 (linker contract, `lib/bootstate`, boot share) and repo 4
(image verification in the gateway). A change that breaks this document is a MAJOR version bump
of the bootloader. The reference implementations are `lib/image` (C) and `tools/tsnsign/tsnsign/fmt.py`
(Python); the shared vectors in `test/vectors/images/` pin their agreement.

All multi-byte fields are little-endian. (UDS payloads are big-endian; see uds-contract.md.)

## 1. Slots and layout

| Slot | ID | Base | Size | `load_addr` (vector table) | Max payload |
|---|---|---|---|---|---|
| A | 0 | `0x08020000` | 384 KB (S5 to S7) | `0x08020200` | `0x5FA00` |
| B | 1 | `0x08080000` | 384 KB (S8 to S10) | `0x08080200` | `0x5FA00` |
| golden | 2 | `0x080E0000` | 128 KB (S11) | `0x080E0200` | `0x1FA00` |

The single source of truth for addresses is `platform/stm32f407/layout.ld` (and the same values in
`lib/layout/tsn_layout.h`). Each release is built twice, once linked for A and once for B (ADR-01).

```
slot base + 0x000  header (32 bytes), then 0xFF fill to 0x200          hashed
slot base + 0x200  payload: vector table first, then code and data     hashed
                   protected TLV area                                  hashed
                   unprotected TLV area: SHA256, KEY_CERT, ED25519_SIG  not hashed
                   0xFF to the end of the slot                          checked at install
```

## 2. Header (32 bytes at the slot base)

| Offset | Size | Field | Rule (reason code if violated) |
|---|---|---|---|
| 0x00 | 4 | `magic` | `0x314E5354` ("TSN1") (HDR_MAGIC) |
| 0x04 | 2 | `hdr_version` | 1 (HDR_MAGIC) |
| 0x06 | 2 | `hdr_size` | `0x0200` (HDR_FIELDS) |
| 0x08 | 4 | `payload_size` | non-zero, multiple of 4, at most the max payload (SIZE) |
| 0x0C | 4 | `load_addr` | slot base + `0x200` (SLOT_MISMATCH) |
| 0x10 | 2 | `prot_tlv_size` | equals the protected area's `total_size` (TLV_FORMAT) |
| 0x12 | 1 | `image_type` | 1 application, 2 golden; must match the slot (HDR_FIELDS, SLOT_MISMATCH) |
| 0x13 | 1 | `slot_id` | the slot it is verified in (SLOT_MISMATCH) |
| 0x14 | 4 | `flags` | bit 0 `DEV_SIGNED`, equal to the certificate's DEV flag; other bits 0 (HDR_FIELDS, CERT_FORMAT) |
| 0x18 | 4 | `reserved0` | 0 (HDR_FIELDS) |
| 0x1C | 4 | `reserved1` | 0 (HDR_FIELDS) |
| 0x20 | 480 | fill | every byte `0xFF` (HDR_FIELDS) |

## 3. TLV areas

Area header: `u16 magic`, `u16 total_size` (including the 4-byte header). Protected magic
`0x7408`, unprotected `0x7409`. Entry: `u16 type`, `u16 len`, `len` value bytes, then `0x00` padding
to a 4-byte boundary (padding not counted in `len`, counted in `total_size`, and must be zero).
The protected area may be at most 800 bytes so both areas fit the 1 KB reserve.

Protected TLVs (bit 15 of the type is the critical bit; an unknown critical type is refused with
TLV_CRITICAL, an unknown non-critical type is ignored):

| Type | Name | Len | Value | Count |
|---|---|---|---|---|
| `0x0101` | SEMVER | 8 | u8 major, u8 minor, u16 patch, u32 build | exactly 1 |
| `0x0102` | SEC_COUNTER | 4 | u32 security counter | exactly 1 |
| `0x0103` | HW_ID | 8 | u16 board (`0x4071`), u16 rev min, u16 rev max, u16 flash KB (1024) | exactly 1 |
| `0x0104` | BUILD_ID | 20 | git commit SHA-1 (traceability only) | 0 or 1 |
| `0x0105` | MIN_KEY_SERIAL | 2 | raises the key serial floor at commit | 0 or 1 |
| `0x8106` | REVOKE_ROOTS | 1 | bitmask of roots to revoke at commit; every bit below the signing root's index, else TLV_FORMAT | 0 or 1 |
| `0x0107` | TRIAL_DEADLINE | 2 | seconds, copied to the boot share (default 120) | 0 or 1 |

A wrong length is TLV_FORMAT; a duplicate or a missing required entry is TLV_MISSING.

Unprotected TLVs, exactly these three in this order (224 bytes including the header):

| Type | Name | Len | Value |
|---|---|---|---|
| `0x0201` | SHA256 | 32 | SHA-256 of slot base to the end of the protected area |
| `0x0202` | KEY_CERT | 112 | the signing key's certificate (section 4) |
| `0x0203` | ED25519_SIG | 64 | Ed25519 over `"TSN1-IMG"` (8 ASCII bytes) followed by the 32-byte digest |

## 4. Key certificate (KCRT, 112 bytes)

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0x00 | 4 | `magic` | `0x5452434B` ("KCRT") |
| 0x04 | 1 | `version` | 1 |
| 0x05 | 1 | `root_index` | 0, 1 or 2 |
| 0x06 | 1 | `key_usage` | bit 0 APP, bit 1 GOLDEN, bit 2 DIAG; non-zero, other bits 0 |
| 0x07 | 1 | `flags` | bit 0 DEV; other bits 0 |
| 0x08 | 2 | `key_serial` | 1 to 65535 |
| 0x0A | 2 | `board_id` | `0x4071`, or `0xFFFF` for any board |
| 0x0C | 4 | `reserved` | 0 |
| 0x10 | 32 | `public_key` | Ed25519 public key, a canonical point of prime order |
| 0x30 | 64 | `signature` | Ed25519 by root `root_index` over `"TSN1-KC"` (7 bytes) followed by bytes 0x00 to 0x2F |

## 5. Verification algorithm

Run in this order; the first failure decides the reason code (spec s6.8.4). The device, routine
0xFF01 and `tsnsign verify` all implement it.

1. Header checks (section 2), then both TLV areas (section 3).
2. HW_ID: board equal, device revision within [min, max], flash KB equal to the flash size register
   (`0x1FFF7A22`) (HW_ID).
3. Security counter at least the floor: the application floor for type 1, the golden floor for
   type 2. Equal is accepted (COUNTER_LOW).
4. Vectors: initial MSP in `(0x20000000, 0x2001F800]` (SRAM below the boot share) or in
   `(0x10000000, 0x10010000]` (CCM, where repo 1's template and repo 3 put the main stack), and
   8-byte aligned; reset vector with bit 0 set
   and its address inside `[load_addr, load_addr + payload_size)` (VECTOR).
5. Recompute SHA-256 over slot base to the end of the protected area and compare with SHA256 (HASH).
6. Certificate: format (CERT_FORMAT); header `DEV_SIGNED` equal to the DEV flag (CERT_FORMAT);
   REVOKE_ROOTS bits below `root_index` (TLV_FORMAT); certificate board (HW_ID); root not revoked
   (ROOT_REVOKED); usage includes APP or GOLDEN as the image type needs (KEY_USAGE); serial at least
   the key serial floor (KEY_REVOKED); no DEV flag in a production build (DEV_KEY); root signature
   (CERT_SIG).
7. Image signature with the certified key over `"TSN1-IMG" || digest` (IMG_SIG).
8. At install only: every byte after the unprotected area to the end of the slot is `0xFF` (TAIL).

Public keys must be canonical encodings and not of small order; the verifier rejects those before
the signature equation runs (threat model TH-23).

Reason codes: 0x00 OK, 0x01 HDR_MAGIC, 0x02 HDR_FIELDS, 0x03 SLOT_MISMATCH, 0x04 SIZE,
0x05 TLV_FORMAT, 0x06 TLV_MISSING, 0x07 TLV_CRITICAL, 0x08 HW_ID, 0x09 COUNTER_LOW, 0x0A VECTOR,
0x0B HASH, 0x0C CERT_FORMAT, 0x0D ROOT_REVOKED, 0x0E KEY_USAGE, 0x0F KEY_REVOKED, 0x10 DEV_KEY,
0x11 CERT_SIG, 0x12 IMG_SIG, 0x13 TAIL, 0x14 TRIAL_EXHAUSTED, 0x15 FLASH.

## 6. Linker contract for application images (repo 3)

The application's linker script `INCLUDE`s `layout.ld`, starts its flash region at the slot base,
and places a 512-byte `.image_header` section filled with `0xFF` before `.isr_vector`:

```
.image_header : { FILL(0xFF); . = . + 0x200; } > SLOT
.isr_vector   : { KEEP(*(.isr_vector)) } > SLOT
```

`objcopy -O binary --gap-fill 0xFF` (or the ELF directly) goes to `tsnsign sign`, which refuses a
non-blank header region and a reset vector outside the requested slot. RAM must end at
`0x2001F800`: the boot share above it belongs to the bootloader.

## 7. Boot state store (S2 `0x08008000`, S3 `0x0800C000`)

Each 16 KB sector starts with a 64-byte header, then 255 record locations of 64 bytes.

Sector header: `u32 magic 0x43455342` ("BSEC"), `u32 erase_count`, `u16 format_version` (1),
`0xFF` fill, `u32 crc32` at 0x3C over bytes 0x00 to 0x3B.

STATE record (spec s6.5.2):

| Offset | Size | Field |
|---|---|---|
| 0x00 | 4 | `magic` `0x52545342` ("BSTR") |
| 0x04 | 4 | `seq` |
| 0x08 | 1 | `rec_version` 1 |
| 0x09 | 1 | `active_slot` (0, 1, 2, `0xFF` none) |
| 0x0A | 1 | `trial_slot` (0, 1, `0xFF`) |
| 0x0B | 1 | `trial_attempts` |
| 0x0C | 3 | `state_a`, `state_b`, `state_g`: EMPTY `0xFF`, PENDING `0x5A`, TRIAL `0x3C`, CONFIRMED `0xA5`, BAD `0x00` |
| 0x0F | 1 | `flags`: bit 0 confirm request, bit 1 OTP tamper, bit 2 protection mismatch seen; unused bits 1 |
| 0x10 | 4 | `sec_floor` |
| 0x14 | 4 | `golden_sec_floor` |
| 0x18 | 2 | `key_serial_floor` |
| 0x1A | 1 | `root_revoked_mask` |
| 0x1B | 1 | `last_event` (1 INSTALL, 2 TRIAL_START, 3 TRIAL_RETRY, 4 CONFIRM_REQ, 5 COMMIT, 6 ROLLBACK, 7 ERASE, 8 GOLDEN, 9 RECOVERY, 10 COMPACT, 11 PROVISION) |
| 0x1C | 1 | `last_reason` (reason code) |
| 0x1D | 3 | reserved `0xFF` |
| 0x20 | 8 | first 8 bytes of the SHA-256 of the slot A image |
| 0x28 | 8 | same for slot B |
| 0x30 | 4 | `version_a` (packed semver: major << 24, minor << 16, patch) |
| 0x34 | 4 | `version_b` |
| 0x38 | 4 | `boot_count` |
| 0x3C | 4 | `crc32` over bytes 0x00 to 0x3B (zlib CRC-32) |

CONFIG record (this repo's contract for the reconciled "CONFIG record"):

| Offset | Size | Field |
|---|---|---|
| 0x00 | 4 | `magic` `0x47464342` ("BCFG") |
| 0x04 | 4 | `seq` (same sequence space as STATE records) |
| 0x08 | 1 | `rec_version` 1 |
| 0x09 | 1 | `node_number` 1 to 8 (`0xFF` unset); the UDS node index is `node_number - 1`, 0 if unset |
| 0x0A | 50 | reserved `0xFF` |
| 0x3C | 4 | `crc32` over bytes 0x00 to 0x3B |

Rules: the newest valid STATE record and the newest valid CONFIG record are in force; a record more
than 2^20 ahead of the next newest is ignored; records are programmed only into blank locations, in
ascending order, CRC word last; compaction erases only the sector that does not hold the newest
STATE record, writes its header first, and copies the newest record of the other type into the new
sector before any new record (so the CONFIG record survives every compaction). Access only through
`lib/bootstate` (bootstate.h, API version 1).

Application-side operations on a store with no valid STATE record: `bs_mark_empty()`,
`bs_mark_pending()` and `bs_confirm_current()` refuse with `BS_ERR_STATE` and write nothing, so an
application that was never booted by this bootloader (no provisioning record) cannot start an
update; its UDS server answers NRC 0x22 (conditionsNotCorrect). `bs_mark_empty()` also refuses the
running slot and the active CONFIRMED slot.

State changes happen at boot. `bs_confirm_current()` sets only flag bit 0 (CONFIRM_REQ event); the
slot stays TRIAL, and is reported as TRIAL in 0xFD00, until the next boot, when the bootloader
re-verifies the image under the new floors, writes CONFIRMED and the new active slot (COMMIT event)
and raises the floors. A tester commits by resetting the node after the request (uds-contract.md
section 5). While the request is pending on the TRIAL slot, 0xFD00 byte 27 bit 6 reads 1
(`bs_fd00_flags()`, since v0.2.1); the commit clears flag bit 0 and the trial slot, so the bit
reads 0 from that boot on.

To bring a node up in Renode with a valid record, see
[renode-bringup.md](renode-bringup.md).

## 8. Boot share (`0x2001F800`, 1 KB, read-only for the application)

```c
typedef struct {
    uint32_t magic;               /* 0x52485342 "BSHR" */
    uint16_t version, size;       /* 1, sizeof(bl_boot_share_t) */
    uint32_t bl_version;          /* packed semver of the bootloader */
    uint8_t  boot_mode;           /* NORMAL 1, TRIAL 2, ROLLBACK 3, GOLDEN 4 */
    uint8_t  boot_slot;
    uint8_t  trial_attempt;
    uint8_t  reset_cause;         /* decoded RCC_CSR: repo 1's bm_reset_cause_t values, see below */
    uint8_t  rollback_reason;
    uint8_t  root_index;
    uint16_t key_serial;
    uint32_t img_version, img_sec_counter;
    uint32_t sec_floor;
    uint16_t key_serial_floor;
    uint16_t trial_deadline_s;
    uint32_t meta_seq;
    uint32_t boot_time_us;
    uint32_t flags;               /* DID 0xFD00 byte 27 bits */
    uint8_t  n_events;
    uint8_t  csr_flags;           /* RCC_CSR[31:24] as read at reset, before the bootloader's RMVF */
    uint8_t  reserved[2];
    struct { uint8_t type; uint8_t rsvd[3]; uint8_t digest[32]; } event[5];
    uint8_t  aggregate[32];       /* agg = SHA256(agg || digest), from 32 zero bytes */
    uint32_t crc32;               /* zlib CRC-32 of every byte before this field */
} bl_boot_share_t;
```

Event types: 1 bootloader (SHA-256 of S0 and S1), 2 option bytes (SHA-256 of the canonical
encoding RDP, WRP mask, BOR, WDG_SW), 3 metadata (SHA-256 of the newest record), 4 image digest,
5 key certificate (SHA-256 of the 112 bytes). The header is `boot/boot_share.h`.

Reset cause. The bootloader reads RCC_CSR at reset and clears the flags (RMVF) so that they describe
one reset only; the application therefore cannot read them from RCC_CSR and must take them from the
boot share. `reset_cause` is the decoded value, with the values and priority of repo 1's
`bm_reset_cause_t` (`bm_reset_resolve()`): 0 unknown, 1 power-on, 2 brown-out, 3 IWDG, 4 WWDG,
5 low-power, 6 software, 7 pin, 8 standby wake; power-on wins over every other flag, then standby,
then BOR, IWDG, WWDG, low-power, software, pin. `csr_flags` keeps the raw flags, RCC_CSR bits 31:24
(LPWR, WWDG, IWDG, SFT, POR, PIN, BOR, RMVF from bit 7 down), for anything the decoding hides. Repo 1's
software reset reason in RTC_BKP4R is untouched by the bootloader and is still read by the
application. Values before contract v0.2.0 were the raw byte in `reset_cause`.

Boot OK mark (SB-REC-06). The bootloader increments the consecutive-failure counter in RTC_BKP1R on
every boot that jumps to an application, and enters recovery with reason 3 when it reads 5 or more
at reset. The application must write 0 to RTC_BKP1R once it is up and healthy, on every boot, not
only in a trial (`firmware/testapp/testapp.c` does it after any confirm request, before it prints
RUNNING). An application that never writes it reaches recovery on the sixth boot since the backup domain was last cleared,
whatever its slot states, because the backup registers survive a system reset (and a Renode
machine reset). In that recovery the counter is reset to 0, and after 2 minutes with no UDS
request the node resets into its active image.
