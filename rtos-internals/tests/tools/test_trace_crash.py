"""T-HOST-20 (la2stats.py on synthetic captures with known answers) and the
host side of T-HOST-21 / FW-FLT-05 (crashdec.py).
@verifies TA-TRC-06 FW-FLT-05
"""
import os
import struct
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "trace"))
sys.path.insert(0, os.path.join(ROOT, "tools", "crash"))

import crashdec  # noqa: E402
import la2stats  # noqa: E402


def vcd(events, end):
    """events: list of (t_us, channel, value). Timescale 1 us."""
    head = ["$timescale 1 us $end"] + [f"$var wire 1 {chr(33 + c)} D{c} $end" for c in range(8)]
    head += ["$enddefinitions $end", "#0"] + [f"0{chr(33 + c)}" for c in range(8)]
    body = []
    for t, c, v in sorted(events):
        body += [f"#{t}", f"{v}{chr(33 + c)}"]
    body.append(f"#{end}")
    return "\n".join(head + body) + "\n"


def set_task(t, tid):
    return [(t, c, (tid >> c) & 1) for c in (0, 1, 2)]


def test_load_and_shares():
    # task 3 runs 0..250 us and 500..600 us, idle otherwise; 1000 us capture
    ev = set_task(0, 3) + set_task(250, 0) + set_task(500, 3) + set_task(600, 0)
    scale, ch = la2stats.parse_vcd(vcd(ev, 1000))
    r = la2stats.analyse(scale, ch)
    assert abs(r["duration_s"] - 1e-3) < 1e-12
    assert abs(r["share"][3] - 0.35) < 1e-9
    assert abs(r["cpu_load"] - 0.35) < 1e-9


def test_isr_and_response():
    ev = []
    # ticks every 1000 us; job marker from 1100 to 1400 and from 2050 to 2900
    for k in range(4):
        ev += [(k * 1000, 4, 1), (k * 1000 + 5, 4, 0)]
    ev += [(1100, 5, 1), (1400, 5, 0), (2050, 5, 1), (2900, 5, 0)]
    ev += [(1200, 3, 1), (1203, 3, 0), (2500, 3, 1), (2507, 3, 0)]
    scale, ch = la2stats.parse_vcd(vcd(ev, 4000))
    r = la2stats.analyse(scale, ch, task=3)
    assert r["isr"]["count"] == 2
    assert abs(r["isr"]["max_s"] - 7e-6) < 1e-12
    p = r["response"]
    assert p["jobs"] == 2
    assert abs(p["min_s"] - 400e-6) < 1e-12   # released by the tick at 1000
    assert abs(p["max_s"] - 900e-6) < 1e-12   # released by the tick at 2000
    assert sum(c for _, c in p["histogram"]) == 2


def crc16(b):
    return crashdec.crc16(b)


def test_crashdec_round_trip():
    ext = bytearray(128)
    ext[0:3] = b"RX\x01"
    ext[3] = 7
    ext[5] = 6
    ext[6:14] = b"env_task"
    ext[18:34] = struct.pack("<IIII", 0xFFFFFFFD, 0x10001000, 0x10001600, 0x10001100)
    ext[34:36] = struct.pack("<H", 12)
    ext[36] = 1
    ext[37:41] = bytes([6, 2, 7, 40])
    ext[126:128] = struct.pack(">H", crc16(bytes(ext[:126])))
    base = bytearray(124)  # the first 124 bytes of repo 1's record, as 0xFD23 sends
    base[84:92] = struct.pack("<II", 0x08020FFF, 0x08021234)  # lr, pc
    base = bytes(base)
    payload = struct.pack("<BBH", 1, 1, len(base)) + base + bytes(ext)
    d = crashdec.decode_did(payload)
    assert d["valid"] and not d["acknowledged"]
    x = d["ext"]
    assert x["class"] == 7 and x["task"] == "env_task" and x["hwm_words"] == 12
    assert x["tasks"] == [(6, 2, 7, 40)]
    bad = bytearray(payload)
    bad[-10] ^= 1
    try:
        crashdec.decode_did(bytes(bad))
        assert False, "corruption not detected"
    except ValueError:
        pass


def test_crashdec_no_record():
    """0xFD23 is always answered; with no record it is 01 00 00 00 only."""
    d = crashdec.decode_did(bytes([1, 0, 0, 0]))
    assert not d["valid"] and d["ext"] is None and d["base"] == b""
    assert crashdec.decode_did(bytes([1, 2, 0, 0]))["acknowledged"]


def test_crashdec_full_record_layout_2():
    """0xFD23 layout 2: repo 1's whole 416-byte record (reason, registers,
    fault status, the assert fields, the fault hook's context, the stack
    snapshot) and the extension round-trip through the decoder."""
    rec = bytearray(416)
    rec[24:28] = struct.pack("<HH", 7, 0)                     # reason assert, flags
    rec[64:96] = struct.pack("<8I", 1, 2, 3, 4, 12, 0x08020FFF, 0x08021234, 0x01000000)
    rec[96:124] = struct.pack("<7I", 0x00010000, 0, 0, 0, 0, 0x70000, 6)
    rec[124:136] = struct.pack("<III", 0x08022222, 0x08023333, 116)
    rec[136:152] = b"uds_server\0\0" + bytes([5, 4, 0]) + b"R"  # name, trace, index, VECTACTIVE
    rec[152:158] = struct.pack("<IH", 0x10002000, 256)
    rec[160:416] = struct.pack("<64I", *range(64))
    ext = bytearray(128)
    ext[0:3] = b"RX\x01"
    ext[3] = 5
    ext[126:128] = struct.pack(">H", crc16(bytes(ext[:126])))
    payload = struct.pack("<BBH", 2, 1, 416) + bytes(rec) + bytes(ext)
    assert len(payload) == 548
    d = crashdec.decode_did(payload)
    r = d["record"]
    assert d["version"] == 2 and d["valid"] and len(d["base"]) == 416
    assert r["reason"] == 7 and r["pc"] == 0x08021234 and r["lr"] == 0x08020FFF
    assert r["assert_line"] == 116 and r["assert_pc"] == 0x08022222
    assert r["task"] == "uds_server" and r["task_index"] == 4 and r["vectactive"] == 0
    assert r["stack"][:3] == [0, 1, 2] and r["stack"][63] == 63
    assert d["ext"]["class"] == 5
    try:
        crashdec.decode_did(payload[:300])
        assert False, "truncated payload accepted"
    except ValueError:
        pass
