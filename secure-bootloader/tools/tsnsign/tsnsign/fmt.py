# SPDX-License-Identifier: Apache-2.0
"""TSN1 image format: build, parse and verify (spec s6.7 to s6.9).

This is the second, independent implementation of the format. The C
verifier in lib/image and this module must agree on every shared vector
in test/vectors/images (TOOL-02, TOOL-03). Reason codes are those of
spec s6.8.4 and image.h.
"""

from __future__ import annotations

import hashlib
import struct
from dataclasses import dataclass, field
from enum import IntEnum

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

from . import edmath

IMG_MAGIC = 0x314E5354
IMG_HDR_VERSION = 1
IMG_HDR_SIZE = 0x200
IMG_HDR_USED = 0x20
IMG_TYPE_APP = 1
IMG_TYPE_GOLDEN = 2
FLAG_DEV_SIGNED = 1

TLV_PROT_MAGIC = 0x7408
TLV_UNPROT_MAGIC = 0x7409
TLV_CRITICAL = 0x8000
TLV_SEMVER = 0x0101
TLV_SEC_COUNTER = 0x0102
TLV_HW_ID = 0x0103
TLV_BUILD_ID = 0x0104
TLV_MIN_KEY_SERIAL = 0x0105
TLV_REVOKE_ROOTS = 0x8106
TLV_TRIAL_DEADLINE = 0x0107
TLV_SHA256 = 0x0201
TLV_KEY_CERT = 0x0202
TLV_ED25519_SIG = 0x0203
UNPROT_TOTAL = 224
TLV_RESERVE = 0x400

KCRT_MAGIC = 0x5452434B
KCRT_VERSION = 1
KCRT_SIZE = 112
USAGE_APP, USAGE_GOLDEN, USAGE_DIAG = 1, 2, 4
KCRT_FLAG_DEV = 1
BOARD_ANY = 0xFFFF

CTX_IMG = b"TSN1-IMG"
CTX_KC = b"TSN1-KC"
CTX_SA = b"TSN1-SA"

BOARD_ID = 0x4071
SRAM_BASE = 0x20000000
BOOT_SHARE = 0x2001F800
CCM_BASE = 0x10000000
CCM_SIZE = 0x10000

SLOTS = {
    "A": (0, 0x08020000, 0x60000),
    "B": (1, 0x08080000, 0x60000),
    "golden": (2, 0x080E0000, 0x20000),
}
SLOT_BY_ID = {v[0]: (k, v[1], v[2]) for k, v in SLOTS.items()}

_KNOWN_PROT = {
    TLV_SEMVER: 8,
    TLV_SEC_COUNTER: 4,
    TLV_HW_ID: 8,
    TLV_BUILD_ID: 20,
    TLV_MIN_KEY_SERIAL: 2,
    TLV_REVOKE_ROOTS: 1,
    TLV_TRIAL_DEADLINE: 2,
}


class Reason(IntEnum):
    OK = 0x00
    HDR_MAGIC = 0x01
    HDR_FIELDS = 0x02
    SLOT_MISMATCH = 0x03
    SIZE = 0x04
    TLV_FORMAT = 0x05
    TLV_MISSING = 0x06
    TLV_CRITICAL = 0x07
    HW_ID = 0x08
    COUNTER_LOW = 0x09
    VECTOR = 0x0A
    HASH = 0x0B
    CERT_FORMAT = 0x0C
    ROOT_REVOKED = 0x0D
    KEY_USAGE = 0x0E
    KEY_REVOKED = 0x0F
    DEV_KEY = 0x10
    CERT_SIG = 0x11
    IMG_SIG = 0x12
    TAIL = 0x13
    TRIAL_EXHAUSTED = 0x14
    FLASH = 0x15


class VerifyError(Exception):
    def __init__(self, reason: Reason, detail: str = "") -> None:
        super().__init__(f"{reason.name}: {detail}" if detail else reason.name)
        self.reason = reason


def pack_version(major: int, minor: int, patch: int) -> int:
    return (major << 24) | (minor << 16) | patch


def tlv(t: int, value: bytes) -> bytes:
    pad = (-len(value)) % 4
    return struct.pack("<HH", t, len(value)) + value + b"\x00" * pad


# ---- key certificates -----------------------------------------------------


@dataclass
class KeyCert:
    root_index: int
    key_usage: int
    flags: int
    key_serial: int
    board_id: int
    public_key: bytes
    signature: bytes = b"\x00" * 64
    version: int = KCRT_VERSION
    magic: int = KCRT_MAGIC
    reserved: int = 0

    def tbs(self) -> bytes:
        return struct.pack(
            "<IBBBBHHI",
            self.magic,
            self.version,
            self.root_index,
            self.key_usage,
            self.flags,
            self.key_serial,
            self.board_id,
            self.reserved,
        ) + self.public_key

    def encode(self) -> bytes:
        return self.tbs() + self.signature

    @staticmethod
    def decode(raw: bytes) -> KeyCert:
        if len(raw) != KCRT_SIZE:
            raise VerifyError(Reason.CERT_FORMAT, "certificate length")
        magic, ver, ri, usage, flags, serial, board, res = struct.unpack_from("<IBBBBHHI", raw)
        return KeyCert(ri, usage, flags, serial, board, raw[16:48], raw[48:112], ver, magic, res)

    def format_ok(self) -> bool:
        return (
            self.magic == KCRT_MAGIC
            and self.version == KCRT_VERSION
            and self.root_index < 3
            and self.key_usage != 0
            and (self.key_usage & ~(USAGE_APP | USAGE_GOLDEN | USAGE_DIAG)) == 0
            and (self.flags & ~KCRT_FLAG_DEV) == 0
            and self.key_serial != 0
            and self.reserved == 0
        )


def ed25519_ok(pub: bytes, sig: bytes, msg: bytes) -> bool:
    """Ed25519 check with the same encoding rules as lib/crypto/ed25519_port.c."""
    if edmath.decode(pub) is None or edmath.is_small_order(pub):
        return False
    try:
        Ed25519PublicKey.from_public_bytes(pub).verify(sig, msg)
    except (InvalidSignature, ValueError):
        return False
    return True


# ---- parsing --------------------------------------------------------------


@dataclass
class Parsed:
    payload_size: int = 0
    load_addr: int = 0
    prot_tlv_size: int = 0
    image_type: int = 0
    slot_id: int = 0
    flags: int = 0
    prot_off: int = 0
    unprot_off: int = 0
    end_off: int = 0
    semver: tuple[int, int, int, int] = (0, 0, 0, 0)
    sec_counter: int = 0
    hw_id: tuple[int, int, int, int] = (0, 0, 0, 0)
    build_id: bytes | None = None
    min_key_serial: int | None = None
    revoke_roots: int | None = None
    trial_deadline: int = 120
    unknown: list[int] = field(default_factory=list)
    sha256: bytes = b""
    kcert: bytes = b""
    sig: bytes = b""


def _rd16(b: bytes, o: int) -> int:
    return int(struct.unpack_from("<H", b, o)[0])


def _rd32(b: bytes, o: int) -> int:
    return int(struct.unpack_from("<I", b, o)[0])


def parse(img: bytes, slot_base: int, slot_id: int) -> Parsed:
    """Header and TLV checks, same order and reason codes as image_parse()."""
    n = len(img)
    p = Parsed()
    if n < IMG_HDR_SIZE + 8:
        raise VerifyError(Reason.SIZE)
    if _rd32(img, 0) != IMG_MAGIC or _rd16(img, 4) != IMG_HDR_VERSION:
        raise VerifyError(Reason.HDR_MAGIC)
    p.payload_size = _rd32(img, 8)
    p.load_addr = _rd32(img, 0x0C)
    p.prot_tlv_size = _rd16(img, 0x10)
    p.image_type = img[0x12]
    p.slot_id = img[0x13]
    p.flags = _rd32(img, 0x14)
    if (
        _rd16(img, 6) != IMG_HDR_SIZE
        or p.flags & ~FLAG_DEV_SIGNED
        or _rd32(img, 0x18)
        or _rd32(img, 0x1C)
        or p.image_type not in (IMG_TYPE_APP, IMG_TYPE_GOLDEN)
    ):
        raise VerifyError(Reason.HDR_FIELDS)
    if any(b != 0xFF for b in img[IMG_HDR_USED:IMG_HDR_SIZE]):
        raise VerifyError(Reason.HDR_FIELDS, "header fill")
    want_type = IMG_TYPE_GOLDEN if slot_id == 2 else IMG_TYPE_APP
    if p.load_addr != slot_base + IMG_HDR_SIZE or p.slot_id != slot_id or p.image_type != want_type:
        raise VerifyError(Reason.SLOT_MISMATCH)
    if (
        p.payload_size == 0
        or p.payload_size % 4
        or n < IMG_HDR_SIZE + TLV_RESERVE
        or p.payload_size > n - IMG_HDR_SIZE - TLV_RESERVE
    ):
        raise VerifyError(Reason.SIZE)

    p.prot_off = IMG_HDR_SIZE + p.payload_size
    magic, total = _rd16(img, p.prot_off), _rd16(img, p.prot_off + 2)
    if (
        magic != TLV_PROT_MAGIC
        or total != p.prot_tlv_size
        or total < 4
        or total % 4
        or total > TLV_RESERVE - UNPROT_TOTAL
    ):
        raise VerifyError(Reason.TLV_FORMAT, "protected area header")
    _parse_protected(img[p.prot_off : p.prot_off + total], p)
    p.unprot_off = p.prot_off + total

    magic, total = _rd16(img, p.unprot_off), _rd16(img, p.unprot_off + 2)
    if magic != TLV_UNPROT_MAGIC or total < 4 or total % 4 or total > UNPROT_TOTAL:
        raise VerifyError(Reason.TLV_FORMAT, "unprotected area header")
    _parse_unprotected(img[p.unprot_off : p.unprot_off + total], p)
    p.end_off = p.unprot_off + total
    return p


def _entries(area: bytes):  # type: ignore[no-untyped-def]
    off, total = 4, len(area)
    while off < total:
        if total - off < 4:
            raise VerifyError(Reason.TLV_FORMAT, "truncated entry")
        t, ln = struct.unpack_from("<HH", area, off)
        padded = (ln + 3) & ~3
        off += 4
        if padded > total - off:
            raise VerifyError(Reason.TLV_FORMAT, "entry past area")
        if any(area[off + ln : off + padded]):
            raise VerifyError(Reason.TLV_FORMAT, "padding")
        yield t, area[off : off + ln]
        off += padded


def _parse_protected(area: bytes, p: Parsed) -> None:
    seen: set[int] = set()
    for t, v in _entries(area):
        if t in _KNOWN_PROT:
            if len(v) != _KNOWN_PROT[t]:
                raise VerifyError(Reason.TLV_FORMAT, f"TLV {t:#06x} length")
            if t in seen:
                raise VerifyError(Reason.TLV_MISSING, f"duplicate {t:#06x}")
            seen.add(t)
            if t == TLV_SEMVER:
                p.semver = struct.unpack("<BBHI", v)
            elif t == TLV_SEC_COUNTER:
                p.sec_counter = struct.unpack("<I", v)[0]
            elif t == TLV_HW_ID:
                p.hw_id = struct.unpack("<HHHH", v)
            elif t == TLV_BUILD_ID:
                p.build_id = v
            elif t == TLV_MIN_KEY_SERIAL:
                p.min_key_serial = struct.unpack("<H", v)[0]
            elif t == TLV_REVOKE_ROOTS:
                p.revoke_roots = v[0]
            elif t == TLV_TRIAL_DEADLINE:
                p.trial_deadline = struct.unpack("<H", v)[0]
        elif t & TLV_CRITICAL:
            raise VerifyError(Reason.TLV_CRITICAL, f"unknown critical {t:#06x}")
        else:
            p.unknown.append(t)
    if not {TLV_SEMVER, TLV_SEC_COUNTER, TLV_HW_ID} <= seen:
        raise VerifyError(Reason.TLV_MISSING)


def _parse_unprotected(area: bytes, p: Parsed) -> None:
    order = [(TLV_SHA256, 32), (TLV_KEY_CERT, KCRT_SIZE), (TLV_ED25519_SIG, 64)]
    vals: list[bytes] = []
    for t, v in _entries(area):
        if len(vals) >= 3:
            raise VerifyError(Reason.TLV_MISSING, "extra entry")
        if t not in (TLV_SHA256, TLV_KEY_CERT, TLV_ED25519_SIG):
            raise VerifyError(Reason.TLV_CRITICAL if t & TLV_CRITICAL else Reason.TLV_FORMAT)
        if t != order[len(vals)][0]:
            if t in [o[0] for o in order[: len(vals)]]:
                raise VerifyError(Reason.TLV_MISSING, "duplicate")
            raise VerifyError(Reason.TLV_FORMAT, "order")
        if len(v) != order[len(vals)][1]:
            raise VerifyError(Reason.TLV_FORMAT, "length")
        vals.append(v)
    if len(vals) != 3:
        raise VerifyError(Reason.TLV_MISSING)
    if len(area) != UNPROT_TOTAL:
        raise VerifyError(Reason.TLV_FORMAT)
    p.sha256, p.kcert, p.sig = vals


# ---- verification -----------------------------------------------------------


@dataclass
class Policy:
    roots: list[bytes]
    app_floor: int = 0
    golden_floor: int = 0
    key_serial_floor: int = 0
    root_revoked_mask: int = 0
    production: bool = False
    board_id: int = BOARD_ID
    board_rev: int = 1
    flash_kb: int = 1024


@dataclass
class Info:
    digest: bytes
    version: int
    sec_counter: int
    key_serial: int
    root_index: int
    image_type: int
    parsed: Parsed


def check_cert(kc: KeyCert, usage: int, pol: Policy) -> None:
    if kc.board_id not in (BOARD_ANY, pol.board_id):
        raise VerifyError(Reason.HW_ID, "certificate board")
    if pol.root_revoked_mask & (1 << kc.root_index):
        raise VerifyError(Reason.ROOT_REVOKED)
    if not kc.key_usage & usage:
        raise VerifyError(Reason.KEY_USAGE)
    if kc.key_serial < pol.key_serial_floor:
        raise VerifyError(Reason.KEY_REVOKED)
    if pol.production and kc.flags & KCRT_FLAG_DEV:
        raise VerifyError(Reason.DEV_KEY)
    if not ed25519_ok(pol.roots[kc.root_index], kc.signature, CTX_KC + kc.tbs()):
        raise VerifyError(Reason.CERT_SIG)


def verify(img: bytes, slot: str, pol: Policy, install: bool = True) -> Info:
    """Full verification in the order of SB-CRY-01. img is the slot content
    (padded with 0xFF to the slot size by the caller or here)."""
    slot_id, base, size = SLOTS[slot]
    if len(img) > size:
        raise VerifyError(Reason.SIZE, "larger than the slot")
    img = img + b"\xff" * (size - len(img))
    p = parse(img, base, slot_id)
    board, rmin, rmax, fkb = p.hw_id
    if board != pol.board_id or not rmin <= pol.board_rev <= rmax or fkb != pol.flash_kb:
        raise VerifyError(Reason.HW_ID)
    floor = pol.golden_floor if p.image_type == IMG_TYPE_GOLDEN else pol.app_floor
    if p.sec_counter < floor:
        raise VerifyError(Reason.COUNTER_LOW, f"{p.sec_counter} < {floor}")
    msp, rv = struct.unpack_from("<II", img, IMG_HDR_SIZE)
    msp_ok = SRAM_BASE < msp <= BOOT_SHARE or CCM_BASE < msp <= CCM_BASE + CCM_SIZE
    if not msp_ok or msp % 8:
        raise VerifyError(Reason.VECTOR, f"MSP {msp:#010x}")
    if not rv & 1 or not p.load_addr <= (rv & ~1) < p.load_addr + p.payload_size:
        raise VerifyError(Reason.VECTOR, f"reset vector {rv:#010x}")
    digest = hashlib.sha256(img[: p.unprot_off]).digest()
    if digest != p.sha256:
        raise VerifyError(Reason.HASH)
    kc = KeyCert.decode(p.kcert)
    if not kc.format_ok():
        raise VerifyError(Reason.CERT_FORMAT)
    if bool(p.flags & FLAG_DEV_SIGNED) != bool(kc.flags & KCRT_FLAG_DEV):
        raise VerifyError(Reason.CERT_FORMAT, "DEV_SIGNED disagrees with the certificate")
    if p.revoke_roots is not None and p.revoke_roots & ~((1 << kc.root_index) - 1) & 0xFF:
        raise VerifyError(Reason.TLV_FORMAT, "REVOKE_ROOTS above the signing root")
    usage = USAGE_GOLDEN if p.image_type == IMG_TYPE_GOLDEN else USAGE_APP
    check_cert(kc, usage, pol)
    if not ed25519_ok(kc.public_key, p.sig, CTX_IMG + digest):
        raise VerifyError(Reason.IMG_SIG)
    if install and any(b != 0xFF for b in img[p.end_off :]):
        raise VerifyError(Reason.TAIL)
    ma, mi, pa, _ = p.semver
    return Info(digest, pack_version(ma, mi, pa), p.sec_counter, kc.key_serial, kc.root_index,
                p.image_type, p)


# ---- building -----------------------------------------------------------------


@dataclass
class ImageSpec:
    slot: str
    version: tuple[int, int, int, int]
    counter: int
    hw: tuple[int, int, int, int] = (BOARD_ID, 1, 255, 1024)
    min_key_serial: int | None = None
    revoke_roots: int | None = None
    trial_deadline: int | None = None
    build_id: bytes | None = None
    dev: bool = False


def build_unsigned(payload: bytes, spec: ImageSpec) -> tuple[bytes, int]:
    """Return (header + payload + protected TLVs, offset of the unprotected area)."""
    slot_id, base, size = SLOTS[spec.slot]
    payload = payload + b"\xff" * ((-len(payload)) % 4)
    if len(payload) > size - IMG_HDR_SIZE - TLV_RESERVE:
        raise ValueError("payload does not fit the slot")
    prot = tlv(TLV_SEMVER, struct.pack("<BBHI", *spec.version))
    prot += tlv(TLV_SEC_COUNTER, struct.pack("<I", spec.counter))
    prot += tlv(TLV_HW_ID, struct.pack("<HHHH", *spec.hw))
    if spec.build_id is not None:
        prot += tlv(TLV_BUILD_ID, spec.build_id)
    if spec.min_key_serial is not None:
        prot += tlv(TLV_MIN_KEY_SERIAL, struct.pack("<H", spec.min_key_serial))
    if spec.revoke_roots is not None:
        prot += tlv(TLV_REVOKE_ROOTS, bytes([spec.revoke_roots]))
    if spec.trial_deadline is not None:
        prot += tlv(TLV_TRIAL_DEADLINE, struct.pack("<H", spec.trial_deadline))
    prot = struct.pack("<HH", TLV_PROT_MAGIC, len(prot) + 4) + prot
    itype = IMG_TYPE_GOLDEN if slot_id == 2 else IMG_TYPE_APP
    hdr = struct.pack(
        "<IHHIIHBBIII",
        IMG_MAGIC,
        IMG_HDR_VERSION,
        IMG_HDR_SIZE,
        len(payload),
        base + IMG_HDR_SIZE,
        len(prot),
        itype,
        slot_id,
        FLAG_DEV_SIGNED if spec.dev else 0,
        0,
        0,
    )
    hdr += b"\xff" * (IMG_HDR_SIZE - len(hdr))
    body = hdr + payload + prot
    return body, len(body)


def finish(body: bytes, cert: bytes, signature: bytes) -> bytes:
    digest = hashlib.sha256(body).digest()
    un = tlv(TLV_SHA256, digest) + tlv(TLV_KEY_CERT, cert) + tlv(TLV_ED25519_SIG, signature)
    un = struct.pack("<HH", TLV_UNPROT_MAGIC, len(un) + 4) + un
    return body + un


def image_message(body: bytes) -> bytes:
    return CTX_IMG + hashlib.sha256(body).digest()
