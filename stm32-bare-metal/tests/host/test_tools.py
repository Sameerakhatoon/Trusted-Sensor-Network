# SPDX-License-Identifier: Apache-2.0
"""Host checks for the Python tools and the target ELF.

UT-FLT-04  crashdecode.py: build-ID lookup, addr2line, refusal on mismatch
UT-LOG-01  tokens are offsets in the non-allocated .logfmt section, unique;
           a call below BM_LOG_LEVEL leaves no format string in the ELF
UT-LOG-03  the log decoder with matching and mismatching build IDs
Framing    bmtool.framing agrees with the C encoder's test vectors
"""
import os
import struct
import subprocess
import sys
import zlib

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "bmtool"))

from bmtool import crash, framing, logdec  # noqa: E402

ELF = os.path.join(ROOT, "build", "fw-debug", "apps", "test_agent.elf")
needs_elf = pytest.mark.skipif(not os.path.exists(ELF), reason="firmware not built (build/fw-debug)")


def _symbols(elf_path):
    from elftools.elf.elffile import ELFFile

    out = {}
    with open(elf_path, "rb") as f:
        elf = ELFFile(f)
        for s in elf.get_section_by_name(".symtab").iter_symbols():
            out.setdefault(s.name, []).append(s)
    return out


def _record(build_id_hex, pc, lr, reason=4, cfsr=1 << 16):
    vals = [crash.MAGIC, 1, crash.SIZE, 0, 3, 61234, reason, 0, bytes.fromhex(build_id_hex),
            0xFFFFFFF9, 0x1000F000, 0, 0, 1, 2, 3, 4, 12, lr, pc, 0x01000000, cfsr, 0, 0, 0, 0, 0x70000, 0,
            0, 0, 0, b"main", 0x1000F000, 32, 0] + [0] * 64
    data = bytearray(struct.pack(crash._FMT, *vals))
    struct.pack_into("<I", data, 12, zlib.crc32(bytes(data[16:])) & 0xFFFFFFFF)
    return bytes(data)


@needs_elf
def test_UT_FLT_04_crashdecode(tmp_path):
    bid = crash.elf_build_id(ELF)
    sym = _symbols(ELF)["bm_fi_inject"][0]["st_value"] & ~1
    rec = _record(bid, sym + 4, sym + 1)
    parsed = crash.parse(rec)
    assert parsed["valid"] and parsed["reason_name"] == "USAGEFAULT" and parsed["cfsr_names"] == ["UNDEFINSTR"]
    p = tmp_path / "rec.bin"
    p.write_bytes(rec)
    tool = os.path.join(ROOT, "tools", "crashdecode.py")
    out = subprocess.run([sys.executable, tool, str(p), "--elf-dir", os.path.dirname(ELF)],
                         capture_output=True, text=True, check=True).stdout
    assert "pc -> bm_fi_inject" in out
    assert "fault_inject.c" in out
    assert "UNDEFINSTR" in out
    # A record from another build is refused against this ELF.
    other = _record("00" * 20, sym, sym)
    p2 = tmp_path / "other.bin"
    p2.write_bytes(other)
    r = subprocess.run([sys.executable, tool, str(p2), "--elf", ELF], capture_output=True, text=True)
    assert r.returncode == 2 and "refusing" in r.stdout


def test_UT_FLT_04_corrupt_record_flagged():
    rec = bytearray(_record("11" * 20, 0x08000101, 0x08000201))
    rec[100] ^= 0xFF
    assert not crash.parse(bytes(rec))["valid"]


@needs_elf
def test_UT_LOG_01_tokens_are_section_offsets():
    from elftools.elf.constants import SH_FLAGS
    from elftools.elf.elffile import ELFFile

    with open(ELF, "rb") as f:
        elf = ELFFile(f)
        sec = elf.get_section_by_name(".logfmt")
        assert sec is not None
        assert not sec["sh_flags"] & SH_FLAGS.SHF_ALLOC, ".logfmt must not be loaded into flash"
        idx = elf.get_section_index(".logfmt")
        data = sec.data()
        toks = [s["st_value"] for s in elf.get_section_by_name(".symtab").iter_symbols()
                if s.name.startswith("_bm_logfmt") and s["st_shndx"] == idx]
    assert toks, "no tokenized log strings found"
    assert len(toks) == len(set(toks)), "tokens must be unique"
    assert 0 not in toks, "offset 0 is reserved"
    for t in toks:
        assert data[t - 1] == 0, "a token starts a string"
        assert data[t:].split(b"\0", 1)[0].count(b"\x1f") == 3
    # BM_LOG_LEVEL is INFO: the DEBUG call in test_cmds.c leaves no string.
    assert b"isr log %d" not in data
    assert b"isr flood %d" in data or b"exti line %d hit %d" in data


@needs_elf
def test_UT_LOG_03_decoder():
    bid, fmts = logdec.load_formats(ELF)
    tok, (_lvl, path, line, fmt) = next((t, v) for t, v in fmts.items() if "boot reset=" in v[3])
    args = [6, 0x14000000, 3, 1]
    rec = bytes([2]) + logdec.put_varint(tok) + bytes([4])
    for a in args:
        rec += bytes([0]) + logdec.put_varint(logdec.zigzag(a))
    good = logdec.Decoder(ELF, bid).decode(rec)
    assert "boot reset=6 csr=14000000 sw=3 crashes=1" in good and path in good
    bad = logdec.Decoder(ELF, "ff" * 20).decode(rec)
    assert "unknown token" in bad and "boot reset" not in bad


def test_framing_matches_c_vectors():
    assert framing.cobs_encode(b"") == b"\x01"
    assert framing.cobs_encode(b"\x00") == b"\x01\x01"
    assert framing.cobs_encode(b"\x11\x22\x00\x33") == b"\x03\x11\x22\x02\x33"
    assert framing.cobs_encode(b"\x11\x00\x00\x00") == b"\x02\x11\x01\x01\x01"
    blk = bytes((i % 255) + 1 for i in range(255))
    assert len(framing.cobs_encode(blk[:254])) == 256 and len(framing.cobs_encode(blk)) == 257
    for n in (0, 1, 253, 254, 255, 264):
        data = bytes((i * 7) & 0xFF for i in range(n))
        assert framing.cobs_decode(framing.cobs_encode(data)) == data
    assert framing.crc32(b"123456789") == 0xCBF43926
    assert framing.crc32_mpeg2(b"123456789") == 0x0376E6E7
    wire = framing.build(0x01, 42, 0, b"\x01\x02\x00\x03")
    f = framing.FrameReader().feed(wire)[0]
    assert (f.type, f.seq, f.body) == (1, 42, b"\x01\x02\x00\x03")
    with pytest.raises(ValueError):
        framing.cobs_decode(b"\x05\x11\x22")
