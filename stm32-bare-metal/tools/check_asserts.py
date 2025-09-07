#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""SA-AST-01: no BM_ASSERT whose expression calls a function returning
bm_err_t. Such a call is a field condition with a side effect, which must
be handled as an error, never asserted (BM-AST-03, BM-AST-05)."""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DIRS = ["bsp", "drivers", "services", "apps"]


def main():
    srcs = [p for d in DIRS for p in (ROOT / d).rglob("*") if p.suffix in (".c", ".h")]
    returning = set()
    for p in srcs:
        for m in re.finditer(r"\bbm_err_t\s+(\w+)\s*\(", p.read_text(errors="ignore")):
            returning.add(m.group(1))
    bad = 0
    count = 0
    for p in srcs:
        text = p.read_text(errors="ignore")
        for m in re.finditer(r"\bBM_ASSERT\s*\(", text):
            if p.name == "bm_assert.h":
                continue
            depth, i = 1, m.end()
            while i < len(text) and depth:
                depth += {"(": 1, ")": -1}.get(text[i], 0)
                i += 1
            expr = text[m.end():i - 1]
            count += 1
            calls = [c for c in re.findall(r"\b(\w+)\s*\(", expr) if c in returning]
            if calls:
                line = text.count("\n", 0, m.start()) + 1
                print(f"{p.relative_to(ROOT)}:{line}: BM_ASSERT calls {calls} (returns bm_err_t)")
                bad += 1
    print(f"check_asserts: {count} BM_ASSERT uses, {bad} violations")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
