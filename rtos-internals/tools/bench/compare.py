#!/usr/bin/env python3
"""T-QEMU-12: run the tk and FreeRTOS benchmark images under QEMU -icount and
print one comparison table, with each kernel's code and RAM taken from the
image's map file (only the objects the linker kept from the kernel library).

    compare.py --qemu qemu-system-arm --tk tq12_tk_bench.elf --tk-map tq12_tk_bench.map \
               --frt tq12_frt_bench.elf --frt-map tq12_frt_bench.map

Prints "TABLE" and the Markdown table on success. The times are instruction
counts under -icount shift=0 (1 ns per instruction): estimates of path
length, not hardware timings (those are T-HIL-10 on the board).
"""
import argparse
import re
import subprocess
import sys

LINE = re.compile(r"^\s*(\.\S+)?\s+0x[0-9a-f]+\s+0x([0-9a-f]+)\s+(\S*lib(tk|frt)_[^(\s]+\.a)\(([^)]+)\)")


def kernel_size(map_path):
    """Code (text, rodata) and RAM (data, bss) of the kernel objects kept in
    the image, from a GNU ld map file. Section names may sit on the line
    before their address and size."""
    code = ram = 0
    pending = None
    with open(map_path) as fh:
        for line in fh:
            if line.startswith("Linker script and memory map"):
                break
        for line in fh:
            m = LINE.match(line)
            if m is None:
                s = line.split()
                pending = s[0] if len(s) == 1 and s[0].startswith(".") else None
                continue
            sect = m.group(1) or pending or ""
            pending = None
            size = int(m.group(2), 16)
            if sect.startswith((".text", ".rodata")):
                code += size
            elif sect.startswith((".data", ".bss", "COMMON")):
                ram += size
    return code, ram


def run(qemu, elf):
    out = subprocess.run([qemu, "-M", "mps2-an386", "-display", "none", "-monitor", "none",
                          "-serial", "stdio", "-semihosting-config", "enable=on,target=native",
                          "-icount", "shift=0,sleep=off", "-kernel", elf],
                         capture_output=True, text=True, timeout=120).stdout
    m = re.search(r"BENCH (\S+) switch_ns (\d+) sem_ns (\d+) isr_ns (\d+)", out)
    if m is None or "RESULT PASS" not in out:
        sys.exit(f"{elf}: no result\n{out}")
    return m.group(1), [int(m.group(i)) for i in (2, 3, 4)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--tk", required=True)
    ap.add_argument("--frt", required=True)
    ap.add_argument("--tk-map", required=True)
    ap.add_argument("--frt-map", required=True)
    ap.add_argument("--out")
    a = ap.parse_args()
    rows = []
    for elf, mp in ((a.tk, a.tk_map), (a.frt, a.frt_map)):
        name, (sw, sem, isr) = run(a.qemu, elf)
        code, ram = kernel_size(mp)
        if code == 0:
            sys.exit(f"{elf}: no kernel objects found in the map file")
        rows.append((name, sw, sem, isr, code, ram))
    t = ["| kernel | yield switch | sem give to take | ISR to task | kernel code (B) | kernel RAM (B) |",
         "|---|---|---|---|---|---|"]
    for r in rows:
        t.append("| %s | %d | %d | %d | %d | %d |" % r)
    text = "\n".join(t)
    print("TABLE (instructions under QEMU -icount shift=0, estimates; sizes from the map files)")
    print(text)
    if a.out:
        with open(a.out, "w") as fh:
            fh.write(text + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
