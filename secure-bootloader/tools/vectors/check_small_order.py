#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Confirm the small-order table in lib/crypto/ed25519_port.c.

Every canonical entry must decode to a point with [8]P = O; the two
non-canonical entries (p and p + 1) must fail to decode canonically; and
the table must cover every Wycheproof small-order public key.
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "tsnsign"))

from tsnsign.edmath import decode, is_prime_order, is_small_order  # noqa: E402


def table() -> list[bytes]:
    src = (ROOT / "lib" / "crypto" / "ed25519_port.c").read_text()
    body = src.split("k_small_order[7][32] = {", 1)[1].split("};", 1)[0]
    rows = re.findall(r"\{([^{}]*)\}", body)
    return [bytes(int(h, 16) for h in re.findall(r"0x([0-9a-f]{2})", r)) for r in rows]


def main() -> int:
    t = table()
    assert len(t) == 7
    for i, e in enumerate(t):
        if i in (5, 6):
            assert decode(e) is None, f"entry {i} should be non-canonical"
        else:
            assert is_small_order(e), f"entry {i} is not small order"
    wp = json.loads((ROOT / "test/vectors/wycheproof/ed25519_test.json").read_text())
    mixed = 0
    for g in wp["testGroups"]:
        pk = bytes.fromhex(g["publicKey"]["pk"])
        if len(pk) != 32:
            continue
        if is_small_order(pk):
            masked = pk[:31] + bytes([pk[31] & 0x7F])
            assert masked in t, f"small-order key not covered: {pk.hex()}"
        elif decode(pk) is not None and not is_prime_order(pk):
            mixed += 1
    print(f"small-order table OK (7 entries); mixed-order Wycheproof groups: {mixed}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
