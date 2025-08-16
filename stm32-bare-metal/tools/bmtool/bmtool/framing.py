# SPDX-License-Identifier: Apache-2.0
"""COBS framing and CRC-32 for the device protocol (spec section 6.10).

Wire format: COBS(header || body || CRC-32 little-endian) followed by 0x00.
Header: version (1), type, seq, flags. CRC-32/ISO-HDLC is zlib.crc32.
"""
import struct
import zlib

VERSION = 1
HDR_LEN = 4
CRC_LEN = 4
MAX_BODY = 256
FLAG_UNSOLICITED = 0x01
FLAG_RESPONSE = 0x02


def cobs_encode(data: bytes) -> bytes:
    out = bytearray([0])
    code_idx = 0
    code = 1
    for b in data:
        if b == 0:
            out[code_idx] = code
            code_idx = len(out)
            out.append(0)
            code = 1
        else:
            out.append(b)
            code += 1
            if code == 0xFF:
                out[code_idx] = code
                code_idx = len(out)
                out.append(0)
                code = 1
    out[code_idx] = code
    return bytes(out)


def cobs_decode(data: bytes) -> bytes:
    out = bytearray()
    i = 0
    n = len(data)
    if n == 0:
        raise ValueError("empty COBS frame")
    while i < n:
        code = data[i]
        if code == 0:
            raise ValueError("zero byte inside a COBS frame")
        if i + code > n:
            raise ValueError("truncated COBS block")
        block = data[i + 1:i + code]
        if 0 in block:
            raise ValueError("zero byte inside a COBS frame")
        out += block
        i += code
        if code != 0xFF and i < n:
            out.append(0)
    return bytes(out)


def crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def crc32_mpeg2(data: bytes, crc: int = 0xFFFFFFFF) -> int:
    for b in data:
        crc ^= b << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7) if crc & 0x80000000 else (crc << 1)
            crc &= 0xFFFFFFFF
    return crc


class Frame:
    __slots__ = ("type", "seq", "flags", "body")

    def __init__(self, ftype, seq, flags, body=b""):
        self.type = ftype
        self.seq = seq
        self.flags = flags
        self.body = bytes(body)

    @property
    def unsolicited(self):
        return bool(self.flags & FLAG_UNSOLICITED)

    @property
    def status(self):
        """First body byte of a response, as a signed bm_err_t."""
        if not self.body:
            return None
        return struct.unpack("<b", self.body[:1])[0]

    def __repr__(self):
        return f"Frame(type=0x{self.type:02x}, seq={self.seq}, flags=0x{self.flags:02x}, body={self.body.hex()})"


def build(ftype: int, seq: int, flags: int = 0, body: bytes = b"") -> bytes:
    if len(body) > MAX_BODY:
        raise ValueError("body too long")
    raw = bytes([VERSION, ftype & 0xFF, seq & 0xFF, flags & 0xFF]) + bytes(body)
    raw += struct.pack("<I", crc32(raw))
    return cobs_encode(raw) + b"\x00"


def parse(raw: bytes) -> Frame:
    """Parse a decoded (un-COBSed) frame; raises ValueError on any error."""
    if len(raw) < HDR_LEN + CRC_LEN:
        raise ValueError("frame too short")
    if len(raw) > HDR_LEN + MAX_BODY + CRC_LEN:
        raise ValueError("frame too long")
    body_end = len(raw) - CRC_LEN
    if crc32(raw[:body_end]) != struct.unpack("<I", raw[body_end:])[0]:
        raise ValueError("bad CRC")
    if raw[0] != VERSION:
        raise ValueError(f"unknown version {raw[0]}")
    return Frame(raw[1], raw[2], raw[3], raw[HDR_LEN:body_end])


class FrameReader:
    """Accumulates bytes; yields Frames and keeps text/garbage separately.

    Bytes between delimiters that do not decode as a frame are kept as
    'text' when they are printable (the boot banner and console lines), and
    counted as errors otherwise, mirroring the device decoder's resync.
    """

    def __init__(self):
        self.buf = bytearray()
        self.errors = 0
        self.text = []

    def feed(self, data: bytes):
        frames = []
        self.buf += data
        while True:
            idx = self.buf.find(b"\x00")
            if idx < 0:
                break
            chunk = bytes(self.buf[:idx])
            del self.buf[:idx + 1]
            if not chunk:
                continue
            try:
                frames.append(parse(cobs_decode(chunk)))
            except ValueError:
                try:
                    txt = chunk.decode("ascii")
                    if all(c.isprintable() or c in "\r\n\t" for c in txt):
                        self.text.append(txt)
                        continue
                except UnicodeDecodeError:
                    pass
                self.errors += 1
        return frames
