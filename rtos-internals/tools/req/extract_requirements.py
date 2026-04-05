#!/usr/bin/env python3
"""extract_requirements.py - build docs/requirements.md from the repo 3
specification: every requirement ID with its text, and the tests that verify
it (spec section 7.9). Run once per spec revision:

  python3 tools/req/extract_requirements.py /path/to/03-rtos-internals.md
"""
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def main():
    spec = open(sys.argv[1], encoding="utf-8").read()
    reqs = {}
    order = []
    for m in re.finditer(r"^- `((?:TK|FW|TA)-[A-Z]+-\d+)` (.+)$", spec, re.M):
        rid, text = m.group(1), m.group(2).strip()
        if rid not in reqs:
            order.append(rid)
        reqs[rid] = text
    trace = {}
    for m in re.finditer(r"^\| ((?:TK|FW|TA)-[A-Z]+-\d+) \| (.+?) \|$", spec, re.M):
        trace[m.group(1)] = m.group(2).strip()
    lines = ["# Requirements", "",
             "Every requirement of the repo 3 specification (section 6), with the tests that",
             "verify it (section 7.9). Tests named T-HOST, T-QEMU, T-RV, T-RENODE, T-SA and",
             "T-FI run in emulation now; T-HIL, T-LA and T-PWR wait for the board and are",
             "skipped in CI as pending hardware. `tools/trace_check.py` checks that every",
             "test ID named here exists in the repository.", ""]
    section = None
    for rid in order:
        prefix = rid.rsplit("-", 1)[0]
        if prefix != section:
            section = prefix
            lines += [f"## {prefix}", "", "| ID | Requirement | Verified by |", "|---|---|---|"]
        text = reqs[rid].replace("|", "\\|")
        lines.append(f"| {rid} | {text} | {trace.get(rid, 'review')} |")
        nxt = order[order.index(rid) + 1] if order.index(rid) + 1 < len(order) else None
        if nxt is None or nxt.rsplit("-", 1)[0] != prefix:
            lines.append("")
    with open(os.path.join(ROOT, "docs", "requirements.md"), "w", newline="\n") as fh:
        fh.write("\n".join(lines))
    print(f"{len(order)} requirements, {len(trace)} traced")


if __name__ == "__main__":
    main()
