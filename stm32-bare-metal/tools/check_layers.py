#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Layer dependency check (section 5.2, BM-STD-03, SA-LAYER-01).

apps may include services, drivers and bsp; services may include drivers and
bsp; drivers may include bsp; bsp includes only bsp. Every quoted include is
resolved to the layer that owns the header; system headers (<...>) are
ignored. Exit status 1 on any upward include.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
LAYERS = ["bsp", "drivers", "services", "apps"]
RANK = {name: i for i, name in enumerate(LAYERS)}


def header_index():
    idx = {}
    for layer in LAYERS:
        for h in (ROOT / layer).rglob("*.h"):
            idx.setdefault(h.name, set()).add(layer)
    return idx


def main():
    idx = header_index()
    errors = 0
    checked = 0
    for layer in LAYERS:
        for src in sorted((ROOT / layer).rglob("*")):
            if src.suffix not in {".c", ".h", ".S"}:
                continue
            for n, line in enumerate(src.read_text(errors="ignore").splitlines(), 1):
                m = re.match(r'\s*#\s*include\s+"([^"]+)"', line)
                if not m:
                    continue
                checked += 1
                name = pathlib.Path(m.group(1)).name
                owners = idx.get(name)
                if not owners:
                    print(f"{src.relative_to(ROOT)}:{n}: include \"{name}\" not found in any layer")
                    errors += 1
                    continue
                lowest = min(RANK[o] for o in owners)
                if lowest > RANK[layer]:
                    print(f"{src.relative_to(ROOT)}:{n}: {layer} includes {name} from {sorted(owners)} (upward)")
                    errors += 1
    print(f"check_layers: {checked} includes checked, {errors} violations")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
