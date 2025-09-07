#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Size report (BM-BLD-05, BLD-SIZE-01).

  sizereport.py build/fw-release/apps [--out size-report.md] [--base other/apps]

Per image: flash and RAM by output section, flash use per module directory
(from the map file's input sections) and the 20 largest symbols (nm). With
--base, a column of differences against another build (the main branch in
CI); a flash growth above 2 percent is flagged.
"""
import argparse
import collections
import pathlib
import re
import subprocess

FLASH_SECTIONS = {".isr_vector", ".note.gnu.build-id", ".text", ".rodata", ".ARM.exidx", ".ARM.extab"}
LOADED_COPIES = {".data", ".ramfunc", ".ccm_data"}


def sections(elf):
    out = subprocess.run(["arm-none-eabi-size", "-A", str(elf)], capture_output=True, text=True, check=True).stdout
    res = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) >= 3 and p[0].startswith(".") and p[1].isdigit():
            res[p[0]] = int(p[1])
    return res


def totals(sec):
    flash = sum(v for k, v in sec.items() if k in FLASH_SECTIONS or k in LOADED_COPIES)
    ram = sum(v for k, v in sec.items() if k in LOADED_COPIES or k in {".bss", ".dma_bss", ".sram2_bss",
                                                                          ".ccm_bss", ".noinit"})
    return flash, ram


def modules(mapfile):
    """Flash bytes per module directory from the map's input sections."""
    per = collections.Counter()
    cur = None
    pat = re.compile(r"^\s*(\.(?:text|rodata)\S*)?\s+0x([0-9a-f]{8})\s+0x([0-9a-f]+)\s+(\S+\.(?:o|obj))")
    for line in pathlib.Path(mapfile).read_text(errors="ignore").splitlines():
        m = pat.match(line)
        if not m:
            m2 = re.match(r"^ (\.(?:text|rodata)\S*)\s*$", line)
            cur = m2.group(1) if m2 else cur
            continue
        addr = int(m.group(2), 16)
        size = int(m.group(3), 16)
        if not 0x08000000 <= addr < 0x08100000 or size == 0:
            continue
        obj = m.group(4)
        mod = "other"
        for d in ("bsp/", "drivers/", "services/", "apps/"):
            i = obj.find(d)
            if i >= 0:
                parts = obj[i:].split("/")
                mod = "/".join(parts[:2])
                break
        if "libc" in obj or "libgcc" in obj or "libnosys" in obj:
            mod = "toolchain libraries"
        per[mod] += size
    return per


def largest(elf, n=20):
    out = subprocess.run(["arm-none-eabi-nm", "--size-sort", "-S", "-r", str(elf)], capture_output=True, text=True,
                         check=True).stdout
    rows = []
    for line in out.splitlines():
        p = line.split()
        if len(p) == 4:
            rows.append((int(p[1], 16), p[2], p[3]))
        if len(rows) >= n:
            break
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dir")
    ap.add_argument("--out", default="size-report.md")
    ap.add_argument("--base")
    a = ap.parse_args()
    lines = ["# Size report", ""]
    flagged = False
    for elf in sorted(pathlib.Path(a.dir).glob("*.elf")):
        sec = sections(elf)
        flash, ram = totals(sec)
        line = f"## {elf.stem}: flash {flash} B, RAM {ram} B (static, excluding the 8 KB stack)"
        if a.base:
            base_elf = pathlib.Path(a.base) / elf.name
            if base_elf.exists():
                bflash, _ = totals(sections(base_elf))
                delta = flash - bflash
                pct = 100.0 * delta / bflash if bflash else 0.0
                line += f", {delta:+d} B ({pct:+.2f} %) against the base"
                if pct > 2.0:
                    line += " **over the 2 percent gate**"
                    flagged = True
        lines += [line, "", "| Section | Bytes |", "|---|---:|"]
        lines += [f"| {k} | {v} |" for k, v in sec.items() if not k.startswith((".debug", ".comment"))]
        mp = elf.with_suffix(".map")
        if mp.exists():
            lines += ["", "| Module | Flash bytes |", "|---|---:|"]
            lines += [f"| {m} | {s} |" for m, s in modules(mp).most_common()]
        lines += ["", "| Largest symbols | Type | Bytes |", "|---|---|---:|"]
        lines += [f"| {name} | {t} | {size} |" for size, t, name in largest(elf)]
        lines.append("")
    pathlib.Path(a.out).write_text("\n".join(lines) + "\n")
    print(f"sizereport: wrote {a.out}")
    return 1 if flagged else 0


if __name__ == "__main__":
    raise SystemExit(main())
