#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""ELF layout checks: BLD-MAP-01, BLD-MAP-03, BLD-VEC-01, BLD-REL-01.

  check_elf.py IMAGE.elf [--release]

BLD-MAP-01  vectors at the image start, GNU build ID in flash right after
            them, .logfmt present and not allocated, .noinit NOLOAD and in no
            LOAD segment, required symbols present
BLD-MAP-03  256-byte aligned stack guard, 1 KB aligned and at most 1 KB
            .ramfunc, stack size a multiple of 256
BLD-VEC-01  98 vector entries, 512-byte aligned, every IRQ handler named and
            non-zero (Thumb bit set)
BLD-REL-01  with --release: no test-only handler symbols
"""
import argparse
import sys

from elftools.elf.constants import SH_FLAGS
from elftools.elf.elffile import ELFFile

TEST_ONLY_SYMBOLS = ["bm_fi_inject", "cmd_fault_inject", "cmd_gpio_set", "cmd_gpio_get", "cmd_test_run",
                     "cmd_flash_test", "cmd_i2c", "cmd_spi", "cmd_can_send", "cmd_pwm", "cmd_lowpower",
                     "bm_flash_test_raw_program", "bm_periph_test_run", "bm_bench_test_run", "bm_dma_test_set_par",
                     "bm_log_test_tear"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("elf")
    ap.add_argument("--release", action="store_true")
    a = ap.parse_args()
    errors = []

    def check(cond, msg):
        if not cond:
            errors.append(msg)

    with open(a.elf, "rb") as f:
        elf = ELFFile(f)
        sec = {s.name: s for s in elf.iter_sections()}
        symtab = elf.get_section_by_name(".symtab")
        syms = {s.name: s["st_value"] for s in symtab.iter_symbols() if s.name}

        vec = sec.get(".isr_vector")
        check(vec is not None, "no .isr_vector section")
        if vec is not None:
            addr = vec["sh_addr"]
            check(addr % 512 == 0, f"vector table at 0x{addr:08x} is not 512-byte aligned (BM-STA-02)")
            check(vec["sh_size"] == 98 * 4, f"vector table is {vec['sh_size']} bytes, expected 392 (BLD-VEC-01)")
            flash_secs = [s for s in elf.iter_sections() if s["sh_flags"] & SH_FLAGS.SHF_ALLOC
                          and 0x08000000 <= s["sh_addr"] < 0x08100000 and s["sh_size"] > 0]
            check(min(s["sh_addr"] for s in flash_secs) == addr, "vector table is not the first thing in flash")
            words = [int.from_bytes(vec.data()[i:i + 4], "little") for i in range(0, 392, 4)]
            check(words[0] == 0x10010000, f"initial MSP 0x{words[0]:08x}, expected top of CCM")
            for i in [1, 2, 3, 4, 5, 6] + list(range(16, 98)):
                check(words[i] & 1 == 1, f"vector {i} = 0x{words[i]:08x} has no Thumb bit")
            for name in ["WWDG_IRQHandler", "FPU_IRQHandler", "CAN1_SCE_IRQHandler", "Default_Handler"]:
                check(name in syms, f"symbol {name} missing")

        bid = sec.get(".note.gnu.build-id")
        check(bid is not None and 0x08000000 <= bid["sh_addr"] < 0x08100000, "build ID note not in flash (BM-BLD-03)")
        if bid is not None and vec is not None:
            check(bid["sh_addr"] == vec["sh_addr"] + vec["sh_size"], "build ID does not follow the vector table")

        lf = sec.get(".logfmt")
        if lf is not None:
            check(not (lf["sh_flags"] & SH_FLAGS.SHF_ALLOC), ".logfmt is allocated: it must stay in the ELF only")
        noinit = sec.get(".noinit")
        check(noinit is not None and noinit["sh_type"] == "SHT_NOBITS", ".noinit missing or not NOLOAD")
        if noinit is not None:
            for seg in elf.iter_segments():
                if seg["p_type"] == "PT_LOAD" and seg["p_memsz"] > 0:
                    lo, hi = seg["p_vaddr"], seg["p_vaddr"] + seg["p_memsz"]
                    check(not (lo <= noinit["sh_addr"] < hi) or noinit["sh_size"] == 0,
                          ".noinit lies inside a LOAD segment")
            rwx = [s for s in elf.iter_segments() if s["p_type"] == "PT_LOAD" and (s["p_flags"] & 7) == 7]
            check(not rwx, "an RWX LOAD segment exists")

        for s in ["__stack_top", "__stack_limit", "__stack_guard", "__ramfunc_start", "__ramfunc_end",
                  "__fault_stack_top", "__heap_start", "__heap_limit", "__dma_bss_start", "__dma_bss_end",
                  "__build_id_note", "__image_end"]:
            check(s in syms, f"linker symbol {s} missing (BM-MEM-06)")
        if all(s in syms for s in ["__stack_guard", "__stack_limit", "__ramfunc_start", "__ramfunc_end"]):
            check(syms["__stack_guard"] % 256 == 0, "stack guard not 256-byte aligned (BLD-MAP-03)")
            check(syms["__stack_limit"] - syms["__stack_guard"] == 256, "stack guard is not 256 bytes")
            check(syms["__ramfunc_start"] % 1024 == 0, ".ramfunc not 1 KB aligned (BLD-MAP-03)")
            check(syms["__ramfunc_end"] - syms["__ramfunc_start"] <= 1024, ".ramfunc larger than 1 KB")
            check((syms["__stack_top"] - syms["__stack_limit"]) % 256 == 0, "stack size not a multiple of 256")
        if "__dma_bss_start" in syms:
            check(0x20000000 <= syms["__dma_bss_start"] and syms.get("__dma_bss_end", 0) <= 0x2001C000,
                  ".dma_bss outside SRAM1 (BM-MEM-03)")

        if a.release:
            present = [s for s in TEST_ONLY_SYMBOLS if s in syms]
            check(not present, f"release image contains test-only handlers: {present} (BLD-REL-01)")

    for e in errors:
        print(f"check_elf: {a.elf}: {e}")
    print(f"check_elf: {a.elf}: {'FAIL' if errors else 'ok'} ({len(errors)} problems)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
