# SPDX-License-Identifier: Apache-2.0
"""Tokenized log decoder (spec section 6.27, BM-LOG-04).

Reads the .logfmt section of the ELF whose build ID matches the device's.
Each record: byte 0 = level | module << 4, varint token (offset in .logfmt),
argument count, then per argument a tag (0 int: zig-zag varint, 1 str:
length + bytes).
"""
import re

LEVELS = ["ERROR", "WARN", "INFO", "DEBUG"]


def get_varint(b, i):
    v = 0
    shift = 0
    while i < len(b):
        c = b[i]
        i += 1
        v |= (c & 0x7F) << shift
        if not c & 0x80:
            return v, i
        shift += 7
    raise ValueError("truncated varint")


def unzigzag(v):
    return (v >> 1) ^ -(v & 1)


def zigzag(v):
    return ((v << 1) ^ (v >> 31)) & 0xFFFFFFFF


def put_varint(v):
    out = bytearray()
    while v >= 0x80:
        out.append((v & 0x7F) | 0x80)
        v >>= 7
    out.append(v)
    return bytes(out)


def parse_record(b):
    level = b[0] & 0x0F
    module = b[0] >> 4
    token, i = get_varint(b, 1)
    nargs = b[i]
    i += 1
    args = []
    for _ in range(nargs):
        tag = b[i]
        i += 1
        if tag == 1:
            n = b[i]
            args.append(b[i + 1:i + 1 + n].decode(errors="replace"))
            i += 1 + n
        else:
            v, i = get_varint(b, i)
            args.append(unzigzag(v))
    return level, module, token, args


def load_formats(elf_path):
    """Return (build_id, {offset: (level, file, line, fmt)})."""
    from elftools.elf.elffile import ELFFile

    from .crash import elf_build_id

    fmts = {}
    with open(elf_path, "rb") as f:
        elf = ELFFile(f)
        sec = elf.get_section_by_name(".logfmt")
        data = sec.data() if sec is not None else b""
    i = 0
    while i < len(data):
        end = data.find(b"\0", i)
        if end < 0:
            break
        s = data[i:end].decode(errors="replace")
        parts = s.split("\x1f", 3)
        if len(parts) == 4:
            fmts[i] = (parts[0], parts[1], parts[2], parts[3])
        i = end + 1
    return elf_build_id(elf_path), fmts


_SPEC = re.compile(r"%(0?\d*)l?([diuxXcs%])")


def render(fmt, args):
    it = iter(args)

    def sub(m):
        flags, conv = m.group(1), m.group(2)
        if conv == "%":
            return "%"
        try:
            v = next(it)
        except StopIteration:
            return "<?>"
        if conv in "xX" and isinstance(v, int):
            v &= 0xFFFFFFFF
        if conv == "u" and isinstance(v, int):
            v &= 0xFFFFFFFF
        pyconv = {"i": "d", "u": "d"}.get(conv, conv)
        try:
            return ("%" + flags + pyconv) % v
        except (TypeError, ValueError):
            return str(v)

    return _SPEC.sub(sub, fmt)


class Decoder:
    def __init__(self, elf_path, device_build_id=None):
        self.build_id, self.fmts = load_formats(elf_path)
        self.match = device_build_id is None or device_build_id == self.build_id

    def decode(self, record):
        level, module, token, args = parse_record(record)
        lvl = LEVELS[level] if level < len(LEVELS) else str(level)
        if not self.match:
            return f"[{lvl}] unknown token {token} (build ID mismatch) args={args}"
        entry = self.fmts.get(token)
        if entry is None:
            return f"[{lvl}] unknown token {token} args={args}"
        _lv, path, line, fmt = entry
        return f"[{lvl}] {path}:{line}: {render(fmt, args)}"
