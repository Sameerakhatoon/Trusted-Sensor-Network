# SPDX-License-Identifier: Apache-2.0
"""Write a provisioned boot state store (S2 and S3, 32 KB) for Renode, so an application can be
brought up without running the bootloader (docs/renode-bringup.md, option B).

The image holds S2 with a valid sector header, one STATE record (seq 1) and optionally one CONFIG
record (seq 2) with the node number, and S3 erased (0xFF; Renode's flash starts as zeros, which the
store would treat as a garbage sector). Load it with:

    sysbus LoadBinary @store.bin 0x08008000

Usage:
    python3 tools/renode/make_store.py --slot-a app_A.tsn [--state-a CONFIRMED|TRIAL]
        [--slot-b app_B.tsn --state-b CONFIRMED|PENDING] [--golden] [--node 1] [--floor 5]
        --out store.bin

With --state-a TRIAL the record says slot A is on its first trial boot, so the application's
bs_confirm_current() is accepted; with the default CONFIRMED it is refused (BS_ERR_STATE), as on
a node that has already committed. The record codec is test/renode/TsnMeta.py's (the bootloader
reads its records in EM-03, so it is checked against lib/bootstate).
"""

from __future__ import annotations

import argparse
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "test" / "renode"))

from TsnMeta import TsnMeta  # noqa: E402

SECTOR = 0x4000
REC = 64


def sector_header(erase_count: int = 1) -> bytes:
    h = bytearray(b"\xff" * REC)
    struct.pack_into("<IIH", h, 0, 0x43455342, erase_count, 1)  # "BSEC", count, format 1
    struct.pack_into("<I", h, 0x3C, zlib.crc32(bytes(h[:60])))
    return bytes(h)


def config_record(seq: int, node: int) -> bytes:
    r = bytearray(b"\xff" * REC)
    struct.pack_into("<II", r, 0, 0x47464342, seq)  # "BCFG"
    r[8] = 1
    r[9] = node
    struct.pack_into("<I", r, 0x3C, zlib.crc32(bytes(r[:60])))
    return bytes(r)


def build(a: str, state_a: str, b: str | None, state_b: str, golden: bool, node: int | None,
          floor: int) -> bytes:
    words = TsnMeta().state_record_words(
        1, "A", state_a, state_b if b else "EMPTY", "CONFIRMED" if golden else "EMPTY",
        digest_a_file=a, digest_b_file=b or "", floor=floor, golden_floor=1 if golden else 0,
        event=11, trial="A" if state_a == "TRIAL" else "none",
        attempts=1 if state_a == "TRIAL" else 0)
    state = struct.pack("<16I", *(int(w, 16) for w in words))
    s2 = sector_header() + state
    if node is not None:
        s2 += config_record(2, node)
    s2 += b"\xff" * (SECTOR - len(s2))
    return s2 + b"\xff" * SECTOR


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--slot-a", required=True)
    ap.add_argument("--state-a", default="CONFIRMED", choices=["CONFIRMED", "TRIAL"])
    ap.add_argument("--slot-b")
    ap.add_argument("--state-b", default="CONFIRMED", choices=["CONFIRMED", "PENDING"])
    ap.add_argument("--golden", action="store_true", help="mark the golden slot CONFIRMED")
    ap.add_argument("--node", type=int, choices=range(1, 9), help="node number (CONFIG record)")
    ap.add_argument("--floor", type=int, default=0, help="security counter floor")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    Path(a.out).write_bytes(build(a.slot_a, a.state_a, a.slot_b, a.state_b, a.golden, a.node,
                                  a.floor))


if __name__ == "__main__":
    main()
