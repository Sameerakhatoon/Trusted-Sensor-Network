#!/usr/bin/env python3
"""logdec.py - decode the node's tokenized event log (spec 6.23, FW-LOG-04).

Input is either the raw USART2 byte stream (COBS frames, each ending in 0x00,
each holding one 16-byte record plus a CRC-16/CCITT-FALSE), or with --did the
payload of UDS DID 0xFD22 (version, count, dropped u16, then records).

  python3 tools/logdec/logdec.py capture.bin
  python3 tools/logdec/logdec.py --did fd22.bin
"""
import argparse
import os
import struct
import sys

import yaml

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
LEVELS = ["DEBUG", "INFO", "WARN", "ERROR", "FATAL"]


def load_events(path=None):
    path = path or os.path.join(ROOT, "app", "config", "events.yaml")
    with open(path) as fh:
        cfg = yaml.safe_load(fh)
    return {e["id"]: e for e in cfg["events"]}


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def cobs_decode(frame):
    out = bytearray()
    i = 0
    while i < len(frame):
        code = frame[i]
        if code == 0 or i + code > len(frame):
            raise ValueError("bad COBS code")
        out += frame[i + 1:i + code]
        i += code
        if code < 0xFF and i < len(frame):
            out.append(0)
    return bytes(out)


def split_frames(stream):
    """Yield (payload or None, raw) for every 0x00-delimited frame."""
    for raw in stream.split(b"\x00"):
        if not raw:
            continue
        try:
            body = cobs_decode(raw)
        except ValueError:
            yield None, raw
            continue
        if len(body) < 3 or crc16(body[:-2]) != struct.unpack(">H", body[-2:])[0]:
            yield None, raw
            continue
        yield body[:-2], raw


def unpack(rec):
    ts, eid, level, task, a0, a1 = struct.unpack("<IHBBII", rec)
    return {"ts_ms": ts, "id": eid, "level": level, "task": task, "arg0": a0, "arg1": a1}


def render(r, events):
    e = events.get(r["id"])
    lvl = LEVELS[r["level"]] if r["level"] < len(LEVELS) else str(r["level"])
    if e is None:
        text = f"unknown event 0x{r['id']:04X} ({r['arg0']}, {r['arg1']})"
        name = "?"
    else:
        text = e["fmt"].format(arg0=r["arg0"], arg1=r["arg1"])
        name = e["name"]
    return f"{r['ts_ms'] / 1000:10.3f} {lvl:5s} task {r['task']} {name}: {text}"


def decode_stream(data, events):
    lines, bad = [], 0
    for body, _ in split_frames(data):
        if body is None or len(body) != 16:
            bad += 1
            continue
        lines.append(render(unpack(body), events))
    return lines, bad


def decode_did(data, events):
    version, count, dropped = struct.unpack("<BBH", data[:4])
    if version != 1:
        raise ValueError(f"unknown DID 0xFD22 layout version {version}")
    lines = [render(unpack(data[4 + 16 * k:20 + 16 * k]), events) for k in range(count)]
    return lines, dropped


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("file")
    ap.add_argument("--did", action="store_true", help="input is a DID 0xFD22 payload")
    ap.add_argument("--events", help="events.yaml of the image that produced the log")
    a = ap.parse_args()
    events = load_events(a.events)
    data = open(a.file, "rb").read()
    if a.did:
        lines, dropped = decode_did(data, events)
        print("\n".join(lines))
        print(f"({dropped} records dropped on the node)")
        return 0
    lines, bad = decode_stream(data, events)
    print("\n".join(lines))
    if bad:
        print(f"({bad} damaged frames skipped)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
