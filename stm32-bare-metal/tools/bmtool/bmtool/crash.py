# SPDX-License-Identifier: Apache-2.0
"""Crash record v1 parsing and decoding (spec section 6.25, BM-FLT-09).

Layout matches services/diag/bm_crash.h (packed, little-endian, 416 bytes).
"""
import os
import shutil
import struct
import subprocess
import zlib

MAGIC = 0x48535243
SIZE = 416
REASONS = ["NONE", "HARDFAULT", "MEMMANAGE", "BUSFAULT", "USAGEFAULT", "NMI", "UNHANDLED_IRQ", "ASSERT",
           "WDG_EARLY"]
FLAGS = {0x1: "FPU_FRAME", 0x2: "FRAME_INVALID", 0x4: "CONSUMED", 0x8: "GUARD_HIT", 0x10: "DEBUGGER"}
CFSR_BITS = [(0, "IACCVIOL"), (1, "DACCVIOL"), (3, "MUNSTKERR"), (4, "MSTKERR"), (5, "MLSPERR"),
             (7, "MMARVALID"), (8, "IBUSERR"), (9, "PRECISERR"), (10, "IMPRECISERR"), (11, "UNSTKERR"),
             (12, "STKERR"), (13, "LSPERR"), (15, "BFARVALID"), (16, "UNDEFINSTR"), (17, "INVSTATE"),
             (18, "INVPC"), (19, "NOCP"), (24, "UNALIGNED"), (25, "DIVBYZERO")]
HFSR_BITS = [(1, "VECTTBL"), (30, "FORCED"), (31, "DEBUGEVT")]

_FMT = "<IIII II HH 20s IIII IIIIIIII IIIIIII III 16s I HH 64I"
assert struct.calcsize(_FMT) == SIZE
_NAMES = ["magic", "version", "size", "crc32", "boot_count", "uptime_ms", "reason", "flags", "build_id",
          "exc_return", "msp", "psp", "control", "r0", "r1", "r2", "r3", "r12", "lr", "pc", "xpsr", "cfsr",
          "hfsr", "mmfar", "bfar", "afsr", "shcsr", "icsr", "assert_pc", "assert_lr", "assert_line", "context",
          "stack_base", "stack_len", "reserved"]


def decode_bits(value, table):
    return [name for bit, name in table if value & (1 << bit)]


def parse(data: bytes) -> dict:
    if len(data) < SIZE:
        raise ValueError(f"record too short ({len(data)} bytes)")
    vals = struct.unpack(_FMT, data[:SIZE])
    rec = dict(zip(_NAMES, vals[:len(_NAMES)]))
    rec["stack"] = list(vals[len(_NAMES):])
    rec["build_id"] = rec["build_id"].hex()
    rec["context"] = rec["context"].split(b"\0", 1)[0].decode(errors="replace")
    rec["crc_ok"] = (zlib.crc32(data[16:SIZE]) & 0xFFFFFFFF) == rec["crc32"]
    rec["valid"] = rec["magic"] == MAGIC and rec["version"] == 1 and rec["size"] == SIZE and rec["crc_ok"]
    rec["reason_name"] = REASONS[rec["reason"]] if rec["reason"] < len(REASONS) else str(rec["reason"])
    rec["flag_names"] = [n for b, n in FLAGS.items() if rec["flags"] & b]
    rec["cfsr_names"] = decode_bits(rec["cfsr"], CFSR_BITS)
    rec["hfsr_names"] = decode_bits(rec["hfsr"], HFSR_BITS)
    return rec


def elf_build_id(elf_path):
    """GNU build ID of an ELF as a hex string, or None."""
    from elftools.elf.elffile import ELFFile

    with open(elf_path, "rb") as f:
        elf = ELFFile(f)
        for sec in elf.iter_sections():
            if sec.name == ".note.gnu.build-id":
                for note in sec.iter_notes():
                    if note["n_type"] == "NT_GNU_BUILD_ID":
                        desc = note["n_desc"]
                        return desc if isinstance(desc, str) else bytes(desc).hex()
    return None


def find_elf(build_id, search_dirs):
    """Find the ELF whose GNU build ID (hex string) matches."""
    build_id = build_id.hex() if isinstance(build_id, (bytes, bytearray)) else build_id
    for d in search_dirs:
        for root, _dirs, files in os.walk(d):
            for fn in files:
                if fn.endswith(".elf"):
                    p = os.path.join(root, fn)
                    try:
                        if elf_build_id(p) == build_id:
                            return p
                    except Exception:
                        continue
    return None


def text_range(elf_path):
    from elftools.elf.elffile import ELFFile

    with open(elf_path, "rb") as f:
        sec = ELFFile(f).get_section_by_name(".text")
        return sec["sh_addr"], sec["sh_addr"] + sec["sh_size"]


def addr2line(elf_path, addrs):
    tool = shutil.which("arm-none-eabi-addr2line") or shutil.which("addr2line")
    if tool is None:
        return ["?"] * len(addrs)
    out = subprocess.run([tool, "-f", "-i", "-p", "-e", elf_path] + [f"0x{a:08x}" for a in addrs],
                         capture_output=True, text=True, check=False).stdout.strip().splitlines()
    return out


def format_record(rec, elf_path=None, index=None):
    lines = []
    up = rec["uptime_ms"]
    hh, rem = divmod(up // 1000, 3600)
    mm, ss = divmod(rem, 60)
    reason = rec["reason_name"]
    bits = rec["cfsr_names"] + rec["hfsr_names"]
    head = f"crash{' #%d' % index if index is not None else ''}  boot {rec['boot_count']}  uptime {hh:02d}:{mm:02d}:{ss:02d}.{up % 1000:03d}"
    head += f"  build {rec['build_id'][:4]}...{rec['build_id'][-2:]}  reason {reason}"
    if bits:
        head += f" ({', '.join(bits)})"
    lines.append(head)
    if not rec["valid"]:
        lines.append("  WARNING: record invalid (magic, version, size or CRC)")
    if rec["flag_names"]:
        lines.append(f"  flags {' '.join(rec['flag_names'])}  context {rec['context']}")
    extra = []
    if "MMARVALID" in rec["cfsr_names"]:
        extra.append(f"MMFAR 0x{rec['mmfar']:08x}")
    if "BFARVALID" in rec["cfsr_names"]:
        extra.append(f"BFAR 0x{rec['bfar']:08x}")
    lines.append("  " + "   ".join(extra + [f"PC 0x{rec['pc']:08x}", f"LR 0x{rec['lr']:08x}"]))
    if reason == "ASSERT":
        lines.append(f"  assert at line {rec['assert_line']}")
    if elf_path:
        pc_lr = addr2line(elf_path, [rec["pc"], rec["lr"] & ~1])
        if pc_lr:
            lines.append(f"  pc -> {pc_lr[0]}")
        if len(pc_lr) > 1:
            lines.append(f"  lr -> {pc_lr[1]}")
        lo, hi = text_range(elf_path)
        cands = [w & ~1 for w in rec["stack"][: rec["stack_len"] // 4] if lo <= (w & ~1) < hi and w & 1]
        if cands:
            for c, where in zip(cands[:6], addr2line(elf_path, cands[:6])):
                lines.append(f"  stack candidate (heuristic) 0x{c:08x} {where}")
    return "\n".join(lines)
