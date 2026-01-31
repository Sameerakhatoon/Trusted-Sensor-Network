#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check that the vendored Monocypher files match their recorded hashes
(spec s9 item 7: third-party crypto vendored unmodified, hash checked in CI)."""

from __future__ import annotations

import hashlib
import sys
from pathlib import Path

D = Path(__file__).resolve().parents[2] / "third_party" / "monocypher"


def main() -> int:
    bad = 0
    for line in (D / "SHA256SUMS").read_text().splitlines():
        want, name = line.split()
        got = hashlib.sha256((D / name).read_bytes()).hexdigest()
        print(f"{'ok ' if got == want else 'BAD'} {name}")
        bad += got != want
    print(f"Monocypher {(D / 'VERSION').read_text().strip()}: {'unmodified' if not bad else 'MODIFIED'}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
