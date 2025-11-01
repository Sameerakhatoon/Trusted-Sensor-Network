#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Decode a crash record (BM-FLT-09).

  crashdecode.py RECORD.bin --elf-dir build/fw-debug/apps
  crashdecode.py --port socket://localhost:3456 --slot 0 --elf-dir ...

Finds the ELF whose GNU build ID matches the record, runs addr2line on PC
and LR, and lists stack words that point into .text (heuristic unwind).
Refuses to symbolise against an ELF with a different build ID.
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "bmtool"))

from bmtool import crash  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("record", nargs="?", help="raw 416-byte record file")
    ap.add_argument("--port")
    ap.add_argument("--slot", type=lambda s: int(s, 0), default=0xFF)
    ap.add_argument("--elf", help="use this ELF (build ID still checked)")
    ap.add_argument("--elf-dir", action="append", default=[])
    a = ap.parse_args()
    if a.port:
        from bmtool.protocol import Client

        with Client(a.port) as cl:
            st, data = cl.get_crash(a.slot)
            if data is None:
                print(f"no record (status {st})")
                return 1
    else:
        data = open(a.record, "rb").read()
    rec = crash.parse(data)
    elf = None
    if a.elf:
        if crash.elf_build_id(a.elf) != rec["build_id"]:
            print(f"build ID mismatch: record {rec['build_id']}, ELF {crash.elf_build_id(a.elf)}; refusing")
            return 2
        elf = a.elf
    elif a.elf_dir:
        elf = crash.find_elf(rec["build_id"], a.elf_dir)
        if elf is None:
            print(f"no ELF with build ID {rec['build_id']} in {a.elf_dir}")
    print(crash.format_record(rec, elf))
    return 0


if __name__ == "__main__":
    sys.exit(main())
