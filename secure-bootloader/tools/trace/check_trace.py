#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""CI-12: traceability check in both directions.

1. Every SB- requirement in docs/requirements.md appears in
   docs/traceability.md with at least one test ID.
2. Every test ID named there exists in the test tree: some file under
   test/, tools/ or .github/ mentions it (a test function, a header
   comment, a Robot test case, a HIL procedure, a CI job name).
3. Every test ID mentioned in the test tree names at least one
   requirement in the traceability table (reverse check).
Prints a summary and exits 1 on any gap.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
# Not preceded by "SB-...-": a requirement ID such as SB-TOOL-nn is not a test ID.
TEST_ID = re.compile(r"(?<![A-Z]-)\b(UT|FZ|EM|HIL|FI|LA|TOOL|CI)-(\d+)\b")
# Test functions named for their ID: test_ut31_..., test_hil07_..., test_la02_..., test_fi03_...
TEST_FN = re.compile(r"\btest_(ut|hil|la|fi|tool)(\d+)_")


def expand(cell: str) -> set[str]:
    ids: set[str] = set()
    for a, b, c in re.findall(r"\b([A-Z]+)-(\d+)(?: to (?:[A-Z]+-)?(\d+))?", cell):
        if a not in {"UT", "FZ", "EM", "HIL", "FI", "LA", "TOOL", "CI"}:
            continue
        lo = int(b)
        hi = int(c) if c else lo
        ids |= {f"{a}-{n:02d}" for n in range(lo, hi + 1)}
    return ids


def norm(tid: str) -> str:
    a, n = tid.split("-")
    return f"{a}-{int(n):02d}"


def main() -> int:
    reqs = re.findall(r"^\| (SB-[A-Z]+-\d+) \|", (ROOT / "docs/requirements.md").read_text(), re.M)
    rows = re.findall(r"^\| (SB-[A-Z]+-\d+) \| ([^|]+) \|",
                      (ROOT / "docs/traceability.md").read_text(), re.M)
    table = {r: expand(t) for r, t in rows}
    errors = []
    for r in reqs:
        if not table.get(r):
            errors.append(f"{r}: no test in traceability.md")
    present: set[str] = set()
    for base in ("test", "tools", ".github", "comparison"):
        for p in (ROOT / base).rglob("*"):
            if p.is_file() and p.suffix in {".c", ".h", ".py", ".robot", ".md", ".yml", ".sh",
                                            ".resc", ".csv"}:
                text = p.read_text(errors="ignore")
                present |= {norm("-".join(m)) for m in TEST_ID.findall(text)}
                present |= {norm(f"{a.upper()}-{n}") for a, n in TEST_FN.findall(text)}
    named = set().union(*table.values()) if table else set()
    for tid in sorted(named - present):
        errors.append(f"{tid}: named in traceability.md but not found in the test tree")
    unmapped = sorted(t for t in present - named if not t.startswith("CI-"))
    for tid in unmapped:
        errors.append(f"{tid}: found in the test tree but traces to no requirement")
    print(f"requirements {len(reqs)}, traced {sum(1 for r in reqs if table.get(r))}, "
          f"test IDs named {len(named)}, present {len(named & present)}")
    for e in errors:
        print("  " + e)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
