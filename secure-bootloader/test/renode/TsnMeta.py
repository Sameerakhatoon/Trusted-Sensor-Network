# SPDX-License-Identifier: Apache-2.0
"""Robot library: build boot state records (docs/image-format.md section 7)
so a Renode test can stage a PENDING image as the application's update
agent would after writing it, without going through UDS. The record codec
here is independent of lib/bootstate (a third implementation, checked by
the bootloader reading it)."""

from __future__ import annotations

import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "tsnsign"))

from tsnsign import fmt  # noqa: E402

ST = {"EMPTY": 0xFF, "PENDING": 0x5A, "TRIAL": 0x3C, "CONFIRMED": 0xA5, "BAD": 0x00}
SLOT = {"A": 0, "B": 1, "golden": 2}


def _parse(path: str) -> fmt.Parsed:
    """Parse an image for the slot its own header names (a test may place it
    in another slot on purpose, as EM-04 does)."""
    img = Path(path).read_bytes()
    _, base, size = fmt.SLOT_BY_ID[img[0x13]]
    return fmt.parse(img + b"\xff" * (size - len(img)), base, img[0x13])


def image_digest(path: str, slot: str) -> bytes:
    """SHA-256 digest an image records in its SHA256 TLV."""
    return _parse(path).sha256


def image_version(path: str, slot: str) -> int:
    p = _parse(path)
    return fmt.pack_version(p.semver[0], p.semver[1], p.semver[2])


class TsnMeta:
    ROBOT_LIBRARY_SCOPE = "GLOBAL"

    def state_record_words(self, seq: int, active: str, state_a: str, state_b: str, state_g: str,
                           digest_a_file: str = "", digest_b_file: str = "", floor: int = 0,
                           golden_floor: int = 0, event: int = 1, flags: int = 0,
                           trial: str = "none", attempts: int = 0) -> list[str]:
        """Return the 16 words of a STATE record as hex strings."""
        r = bytearray(b"\xff" * 64)
        da = image_digest(digest_a_file, "A")[:8] if digest_a_file else b"\xff" * 8
        db = image_digest(digest_b_file, "B")[:8] if digest_b_file else b"\xff" * 8
        va = image_version(digest_a_file, "A") if digest_a_file else 0xFFFFFFFF
        vb = image_version(digest_b_file, "B") if digest_b_file else 0xFFFFFFFF
        struct.pack_into("<II", r, 0, 0x52545342, int(seq))
        r[8] = 1
        r[9] = SLOT.get(active, 0xFF)
        r[10] = SLOT.get(trial, 0xFF)
        r[11] = int(attempts)
        r[12], r[13], r[14] = ST[state_a], ST[state_b], ST[state_g]
        r[15] = (int(flags) & 7) | 0xF8
        struct.pack_into("<IIHB", r, 0x10, int(floor), int(golden_floor), 0, 0)
        r[0x1B] = int(event)
        r[0x1C] = 0
        r[0x20:0x28] = da
        r[0x28:0x30] = db
        struct.pack_into("<IIII", r, 0x30, va, vb, 1, 0)
        struct.pack_into("<I", r, 0x3C, zlib.crc32(bytes(r[:60])))
        return [f"0x{w:08X}" for w in struct.unpack("<16I", r)]
