#!/usr/bin/env python3
"""crashdec.py - decode a crash record read over UDS DID 0xFD23 and resolve
its addresses with addr2line against the ELF of the image that crashed
(spec 6.25, FW-FLT-05).

DID 0xFD23 payload: u8 version, u8 flags, u16 base length L, L bytes of
repo 1's base record (passed through; its own decoder is repo 1's
tools/crashdecode.py), then the 128-byte RTOS extension.

  python3 tools/crash/crashdec.py fd23.bin --elf build/stm32f407/app/node_slotA.elf
"""
import argparse
import shutil
import struct
import subprocess
import sys

CLASSES = {1: "HardFault", 2: "MemManage", 3: "BusFault", 4: "UsageFault", 5: "assert",
           6: "stack overflow", 7: "watchdog starvation", 8: "deadline-miss escalation"}
STATES = {0: "ready", 1: "running", 2: "blocked", 3: "suspended", 4: "deleted"}


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def decode_ext(ext):
    if len(ext) != 128 or ext[:3] != b"RX\x01":
        raise ValueError("not an RTOS extension")
    if crc16(ext[:126]) != struct.unpack(">H", ext[126:])[0]:
        raise ValueError("RTOS extension CRC mismatch")
    x = {"class": ext[3], "handler_mode": bool(ext[4]), "trace": ext[5],
         "task": ext[6:18].split(b"\0")[0].decode(errors="replace")}
    x["exc_return"], x["stack_lo"], x["stack_hi"], x["sp"] = struct.unpack("<IIII", ext[18:34])
    x["hwm_words"] = struct.unpack("<H", ext[34:36])[0]
    n = ext[36]
    x["tasks"] = [tuple(ext[37 + 4 * i:41 + 4 * i]) for i in range(min(n, 22))]
    return x


def decode_did(payload):
    """Layout 2: the whole 416-byte record. Layout 1 (before the cap was
    raised) carried its first 124 bytes; both are read."""
    version, flags, base_len = struct.unpack("<BBH", payload[:4])
    if version not in (1, 2):
        raise ValueError(f"unknown 0xFD23 layout {version}")
    if not flags & 1:  # no valid record: <version> <flags> 00 00 and nothing more
        return {"version": version, "valid": False, "acknowledged": bool(flags & 2), "base": b"",
                "ext": None, "record": None}
    base = payload[4:4 + base_len]
    if len(base) != base_len:
        raise ValueError(f"0xFD23 truncated: {len(base)} of {base_len} record bytes")
    ext = payload[4 + base_len:4 + base_len + 128]
    return {"version": version, "valid": True, "acknowledged": bool(flags & 2), "base": base,
            "ext": decode_ext(ext), "record": decode_record(base)}


# repo 1's bm_crash_record_v1 (services/diag/bm_crash.h, 416 bytes): lr at
# 84, pc at 88 (its _Static_assert on pc), the stack snapshot at 160
REC_LR, REC_PC = 84, 88
REC_SIZE = 416
REASONS = {0: "none", 1: "HardFault", 2: "MemManage", 3: "BusFault", 4: "UsageFault", 5: "NMI",
           6: "unhandled IRQ", 7: "assert", 8: "WWDG early wake-up"}


def decode_record(base):
    """The fields of repo 1's record that are present in base."""
    r = {}
    if len(base) >= 28:
        r["reason"], r["flags"] = struct.unpack("<HH", base[24:28])
    if len(base) >= 96:
        r["r0"], r["r1"], r["r2"], r["r3"], r["r12"], r["lr"], r["pc"], r["xpsr"] =             struct.unpack("<8I", base[64:96])
    if len(base) >= 124:
        r["cfsr"], r["hfsr"], r["mmfar"], r["bfar"], r["afsr"], r["shcsr"], r["icsr"] =             struct.unpack("<7I", base[96:124])
    if len(base) >= REC_SIZE:
        r["assert_pc"], r["assert_lr"], r["assert_line"] = struct.unpack("<III", base[124:136])
        ctx = base[136:152]
        if ctx[15:16] == b"R":  # written by repo 3's fault hook
            r["task"] = ctx[:12].split(b"\0")[0].decode(errors="replace")
            r["trace_id"], r["task_index"], r["vectactive"] = ctx[12], ctx[13], ctx[14]
        r["stack_base"], r["stack_len"] = struct.unpack("<IH", base[152:158])
        r["stack"] = list(struct.unpack("<64I", base[160:416]))
    return r


def addr2line(elf, addrs):
    tool = shutil.which("arm-none-eabi-addr2line")
    if tool is None or elf is None:
        return {}
    out = subprocess.run([tool, "-f", "-C", "-e", elf] + [hex(a) for a in addrs],
                         capture_output=True, text=True).stdout.splitlines()
    return {a: f"{out[2 * i]} at {out[2 * i + 1]}" for i, a in enumerate(addrs) if 2 * i + 1 < len(out)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("file")
    ap.add_argument("--elf")
    a = ap.parse_args()
    d = decode_did(open(a.file, "rb").read())
    x = d["ext"]
    print(f"record valid={d['valid']} acknowledged={d['acknowledged']}, base {len(d['base'])} bytes")
    if x is None:
        print("no crash recorded")
        return 0
    print(f"class: {CLASSES.get(x['class'], x['class'])}, in {'handler' if x['handler_mode'] else 'thread'} mode")
    print(f"task: {x['task']} (trace ID {x['trace']}), SP {x['sp']:08x} in "
          f"[{x['stack_lo']:08x}, {x['stack_hi']:08x}), {x['hwm_words']} words free at worst")
    print(f"EXC_RETURN {x['exc_return']:08x}")
    rec = d["record"]
    if "reason" in rec:
        print(f"reason: {REASONS.get(rec['reason'], rec['reason'])}")
    if "task" in rec:
        print(f"hook context: task {rec['task']} (index {rec['task_index']}), VECTACTIVE {rec['vectactive']}")
    if rec.get("assert_line"):
        print(f"assert at line {rec['assert_line']}, pc {rec['assert_pc']:08x}")
    for tid, st, prio, margin in x["tasks"]:
        print(f"  trace {tid}: {STATES.get(st, st)}, priority {prio}, stack margin {margin} percent")
    if len(d["base"]) >= REC_PC + 4:
        lr, pc = struct.unpack("<II", d["base"][REC_LR:REC_PC + 4])
        for addr, where in addr2line(a.elf, [pc, lr]).items():
            print(f"{addr:08x}: {where}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
