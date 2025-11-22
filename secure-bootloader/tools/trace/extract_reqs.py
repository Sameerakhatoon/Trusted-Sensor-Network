#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate docs/requirements.md and docs/traceability.md from the spec.

The design specification (02-secure-bootloader.md, in the author's
resources repository) is the source of the SB- requirement texts and of
the requirement-to-test table in its section 7.9. Run once per spec
revision:  tools/trace/extract_reqs.py PATH/TO/02-secure-bootloader.md
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def main() -> int:
    spec = Path(sys.argv[1]).read_text()
    reqs: list[tuple[str, str]] = []
    for m in re.finditer(r"^- \*\*(SB-[A-Z]+-\d+)\*\*(?: \(stretch\))?: (.*)$", spec, re.M):
        reqs.append((m.group(1), m.group(2).strip()))
    trace = spec.split("### 7.9 Traceability", 1)[1].split("## 8.", 1)[0]
    rows = re.findall(r"^\| (SB-[A-Z]+-\d+) \| ([^|]+) \|", trace, re.M)
    out = ["# Requirements", "",
           "Every requirement of the design specification (02-secure-bootloader.md, section 6",
           "and 7.7), with its ID. `tools/trace/check_trace.py` (CI-12) checks that each one",
           "maps to at least one test in [traceability.md](traceability.md) and that each",
           "named test exists in the tree.", "",
           "| ID | Requirement |", "|---|---|"]
    out += [f"| {i} | {t} |" for i, t in reqs]
    (ROOT / "docs" / "requirements.md").write_text("\n".join(out) + "\n")
    t = ["# Traceability", "", "Requirement to tests, from the specification's section 7.9. "
         "HIL, LA and FI-03/FI-04 tests are written and waiting (\"pending hardware\").", "",
         "| Requirement | Tests |", "|---|---|"]
    t += [f"| {r} | {tests.strip()} |" for r, tests in rows]
    (ROOT / "docs" / "traceability.md").write_text("\n".join(t) + "\n")
    print(f"{len(reqs)} requirements, {len(rows)} trace rows")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
