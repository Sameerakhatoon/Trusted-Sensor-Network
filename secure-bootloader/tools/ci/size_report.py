#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""CI-04: size gate and per-object table from a GNU ld map file.

Sums, per input object (or archive member), the bytes it contributes to
.text, .rodata, .data (load image) and the vector table, then checks
.text + .data against the limit (SB-SIZE-01: 30,720 bytes). Prints a
markdown table, largest first, suitable for a CI job summary.

    size_report.py bootloader.map [--limit 30720] [--top 25]
"""

from __future__ import annotations

import argparse
import re
import sys
from collections import defaultdict
from pathlib import Path

FLASH_OUT = {".isr_vector", ".note.gnu.build-id", ".text", ".rodata", ".ARM.exidx", ".ARM.extab",
             ".data", ".ramfunc", ".ccm_data"}


def parse(map_text: str) -> tuple[dict[str, int], int]:
    per: dict[str, int] = defaultdict(int)
    total = 0
    out_sec = None
    pending_name: str | None = None
    for line in map_text.splitlines():
        m = re.match(r"^(\.[\w.]+)\s+0x[0-9a-f]+\s+0x([0-9a-f]+)", line)
        if m and not line.startswith(" "):
            out_sec = m.group(1)
            if out_sec in FLASH_OUT:
                total += int(m.group(2), 16)
            continue
        if re.match(r"^\.[\w.]+\s*$", line):
            out_sec = line.strip()
            continue
        if out_sec not in FLASH_OUT:
            continue
        m = re.match(r"^ (\.[\w.$]+)\s*$", line)
        if m:
            pending_name = m.group(1)
            continue
        m = re.match(r"^ ?(\.[\w.$]+)?\s+0x[0-9a-f]+\s+0x([0-9a-f]+)\s+(\S+)", line)
        if m and (m.group(1) or pending_name):
            size = int(m.group(2), 16)
            obj = m.group(3)
            obj = re.sub(r".*/", "", obj)
            per[obj] += size
            pending_name = None
    return per, total


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("map", type=Path)
    ap.add_argument("--limit", type=int, default=30720)
    ap.add_argument("--top", type=int, default=25)
    ap.add_argument("--elf", type=Path, help="measure .text + .data with arm-none-eabi-size")
    a = ap.parse_args()
    per, total = parse(a.map.read_text())
    if a.elf:
        import subprocess

        out = subprocess.run(["arm-none-eabi-size", str(a.elf)], capture_output=True, text=True,
                             check=True).stdout.splitlines()[1].split()
        total = int(out[0]) + int(out[1])  # SB-SIZE-01: .text + .data
    print(f"### Bootloader size: {total} bytes of .text + .data (limit {a.limit})\n")
    print("| object | bytes |\n|---|---:|")
    for obj, sz in sorted(per.items(), key=lambda kv: -kv[1])[: a.top]:
        print(f"| {obj} | {sz} |")
    ok = total <= a.limit
    print(f"\n{'PASS' if ok else 'FAIL'}: {total} <= {a.limit}" if ok else f"\nFAIL: {total} > {a.limit}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
