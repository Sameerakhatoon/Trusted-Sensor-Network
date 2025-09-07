#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""BLD-SVD-01: check the hand-written register structs against ST's SVD.

The SVD (tests/data/STM32F40x.svd.gz) is test data only and is never
compiled in (ADR-003). For each struct in bsp/regs/bm_regs.h this script
computes field offsets the way the compiler lays them out (all registers are
32-bit, arrays and nested register blocks expanded), maps each field to the
SVD register name, and compares offsets. Fields with a "reset 0x..." comment
also have their reset value compared. Exit status 1 on any mismatch.
"""
import gzip
import pathlib
import re
import sys
import xml.etree.ElementTree as ET

ROOT = pathlib.Path(__file__).resolve().parent.parent
HDR = ROOT / "bsp" / "regs" / "bm_regs.h"
SVD = ROOT / "tests" / "data" / "STM32F40x.svd.gz"

# Reset values where this SVD (v1.5) disagrees with RM0090 and RM0090 is
# followed: FLASH_OPTCR resets to 0x0FFFAAED (RM0090 flash option control
# register), PWR_CR to 0x00004000 on the F405/407 (VOS = 1), CAN_BTR to
# 0x01230000 (RM0090 bxCAN bit timing register).
SVD_RESET_ERRATA = {("FLASH", "OPTCR"), ("PWR", "CR"), ("CAN1", "BTR")}

# struct name -> (SVD peripheral, name mapper for array elements)
STRUCTS = {
    "bm_rcc_t": "RCC", "bm_flashif_t": "FLASH", "bm_pwr_t": "PWR", "bm_gpio_regs_t": "GPIOA",
    "bm_syscfg_t": "SYSCFG", "bm_exti_regs_t": "EXTI", "bm_dma_regs_t": "DMA1", "bm_usart_regs_t": "USART2",
    "bm_spi_regs_t": "SPI1", "bm_i2c_regs_t": "I2C1", "bm_can_regs_t": "CAN1", "bm_tim_regs_t": "TIM2",
    "bm_adc_regs_t": "ADC1", "bm_adc_common_regs_t": "C_ADC", "bm_iwdg_regs_t": "IWDG",
    "bm_wwdg_regs_t": "WWDG", "bm_rtc_regs_t": "RTC", "bm_crc_regs_t": "CRC", "bm_dbgmcu_regs_t": "DBG",
}


def element_name(struct, field, idx, sub=None):
    """SVD name of element idx of an array field (sub: nested field)."""
    if struct == "bm_gpio_regs_t" and field == "AFR":
        return ["AFRL", "AFRH"][idx]
    if field in ("EXTICR", "JOFR", "JDR", "CCR") and sub is None:
        return f"{field}{idx + 1}"
    if field == "BKP":
        return f"BKP{idx}R"
    if field == "STREAM":
        return f"S{idx}{sub}"
    if field == "TX":
        return {"TIR": f"TI{idx}R", "TDTR": f"TDT{idx}R", "TDLR": f"TDL{idx}R", "TDHR": f"TDH{idx}R"}[sub]
    if field == "RX":
        return {"RIR": f"RI{idx}R", "RDTR": f"RDT{idx}R", "RDLR": f"RDL{idx}R", "RDHR": f"RDH{idx}R"}[sub]
    if field == "FILTER":
        return f"F{idx}{sub[1:]}"  # FR1 -> F0R1
    return f"{field}{idx}"


def parse_structs(text):
    structs = {}
    for m in re.finditer(r"typedef struct \{(.*?)\} (\w+);", text, re.S):
        body, name = m.group(1), m.group(2)
        fields = []
        for line in body.splitlines():
            fm = re.match(r"\s*(?:volatile\s+)?(\w+)\s+(\w+)(?:\[(\d+)\])?;(.*)", line)
            if not fm:
                continue
            typ, fname, count, rest = fm.group(1), fm.group(2), fm.group(3), fm.group(4)
            rm = re.search(r"reset (0x[0-9A-Fa-f]+)", rest)
            fields.append((typ, fname, int(count) if count else None, int(rm.group(1), 16) if rm else None))
        structs[name] = fields
    return structs


def size_of(structs, typ):
    if typ in ("uint32_t",):
        return 4
    return sum(size_of(structs, t) * (c or 1) for t, _, c, _ in structs[typ])


def layout(structs, sname):
    """Yield (svd_name or None, offset, reset or None)."""
    off = 0
    for typ, fname, count, reset in structs[sname]:
        n = count or 1
        esize = size_of(structs, typ)
        for i in range(n):
            if fname.startswith("reserved"):
                pass
            elif typ == "uint32_t":
                yield (fname if count is None else element_name(sname, fname, i)), off + i * esize, reset
            else:
                sub_off = 0
                for st, sf, sc, sr in structs[typ]:
                    yield element_name(sname, fname, i, sf), off + i * esize + sub_off, None
                    sub_off += size_of(structs, st) * (sc or 1)
        off += esize * n


def svd_int(text):
    """SVD numbers are hex with 0x, or bare digits that the file means as hex."""
    t = text.strip().lower()
    return int(t, 16) if not t.startswith("0x") and any(c in "abcdef" for c in t) or len(t) == 8 else int(t, 0)


def svd_registers():
    root = ET.fromstring(gzip.decompress(SVD.read_bytes()))
    periphs = {}
    by_name = {p.findtext("name"): p for p in root.iter("peripheral")}
    for name, p in by_name.items():
        src = p
        if p.get("derivedFrom"):
            src = by_name[p.get("derivedFrom")]
        regs = {}
        for r in src.iter("register"):
            regs[r.findtext("name")] = (svd_int(r.findtext("addressOffset")),
                                        svd_int(r.findtext("resetValue")) if r.findtext("resetValue") else None)
        periphs[name] = regs
    return periphs


def main():
    structs = parse_structs(HDR.read_text())
    svd = svd_registers()
    checked = mismatches = missing = 0
    for sname, pname in STRUCTS.items():
        regs = svd.get(pname, {})
        for reg, off, reset in layout(structs, sname):
            if reg not in regs:
                missing += 1
                continue
            soff, sreset = regs[reg]
            checked += 1
            if soff != off:
                mismatches += 1
                print(f"svdcheck: {sname}.{reg}: header offset 0x{off:03x}, SVD 0x{soff:03x}")
            if reset is not None and sreset is not None and reset != sreset and (pname, reg) not in SVD_RESET_ERRATA:
                mismatches += 1
                print(f"svdcheck: {sname}.{reg}: header reset 0x{reset:08x}, SVD 0x{sreset:08x}")
    print(f"svdcheck: {checked} registers compared, {mismatches} mismatches, {missing} names not in the SVD")
    return 1 if mismatches else 0


if __name__ == "__main__":
    sys.exit(main())
