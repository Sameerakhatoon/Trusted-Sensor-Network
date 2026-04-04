#!/usr/bin/env python3
"""T-SA-03: the map-file size budget gate.

Reads the PT_LOAD segments of the linked stm32f407 images and reports usage per
memory region, then fails if a region is over its budget (spec section 7,
T-SA-03, and the memory-placement rules in spec 6.13):

  - flash under 200 KB of the 384 KB execution slot
  - main SRAM (SRAM1 plus SRAM2, 128 KB) under 96 KB
  - CCM (64 KB) usage listed, no hard limit (stacks, TCBs and kernel objects)

Flash use is the bytes actually stored in flash (each load segment's file size
with a physical address in flash, so .data's flash copy is counted). RAM use is
each segment's memory size, placed by its virtual address.

Usage: size_budget.py <elf> [<elf> ...]
Exit non-zero if any image is over budget or an image is missing.
"""
import sys

from elftools.elf.elffile import ELFFile

# region: (start, end_exclusive, budget_bytes or None for report-only)
FLASH = (0x08000000, 0x08100000)
SRAM = (0x20000000, 0x20020000)   # SRAM1 (112 KB) + SRAM2 (16 KB)
CCM = (0x10000000, 0x10010000)    # 64 KB core-coupled, not DMA-reachable
FLASH_BUDGET = 200 * 1024
SRAM_BUDGET = 96 * 1024


def _in(addr, region):
    return region[0] <= addr < region[1]


def usage(path):
    flash = sram = ccm = 0
    with open(path, "rb") as fh:
        elf = ELFFile(fh)
        for seg in elf.iter_segments():
            if seg["p_type"] != "PT_LOAD":
                continue
            pa, va = seg["p_paddr"], seg["p_vaddr"]
            fs, ms = seg["p_filesz"], seg["p_memsz"]
            if _in(pa, FLASH):
                flash += fs
            if _in(va, SRAM):
                sram += ms
            elif _in(va, CCM):
                ccm += ms
    return flash, sram, ccm


def main(argv):
    if not argv:
        print("usage: size_budget.py <elf> [<elf> ...]", file=sys.stderr)
        return 2
    rc = 0
    for path in argv:
        try:
            flash, sram, ccm = usage(path)
        except OSError as e:
            print(f"{path}: cannot read ({e})", file=sys.stderr)
            rc = 1
            continue
        name = path.rsplit("/", 1)[-1]
        print(f"{name}:")
        for label, used, budget, total in (
            ("flash", flash, FLASH_BUDGET, 384 * 1024),
            ("SRAM ", sram, SRAM_BUDGET, 128 * 1024),
            ("CCM  ", ccm, None, 64 * 1024),
        ):
            pct = 100.0 * used / total
            cap = f" / {budget // 1024} KB budget" if budget is not None else " (listed)"
            flag = ""
            if budget is not None and used >= budget:
                flag = "  OVER BUDGET"
                rc = 1
            print(f"  {label} {used:7d} B ({used / 1024:6.1f} KB, {pct:4.1f}% of "
                  f"{total // 1024} KB){cap}{flag}")
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
