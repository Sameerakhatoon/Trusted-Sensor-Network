# SPDX-License-Identifier: Apache-2.0
"""Links for the UDS client: the COBS UART framing (spec s6.11) over a TCP
socket (Renode server socket terminal) or a serial port, and ISO-TP over
SocketCAN with can-isotp (bench and vcan)."""

from __future__ import annotations

import re
import socket
import struct
import time
import zlib
from typing import Protocol

TYPE_UDS, TYPE_LOG, TYPE_BANNER = 1, 2, 3


def cobs_encode(data: bytes) -> bytes:
    out = bytearray()
    block = bytearray()
    for b in data:
        if b == 0:
            out.append(len(block) + 1)
            out += block
            block = bytearray()
        else:
            block.append(b)
            if len(block) == 254:
                out.append(255)
                out += block
                block = bytearray()
    out.append(len(block) + 1)
    out += block
    return bytes(out)


def cobs_decode(enc: bytes) -> bytes:
    out = bytearray()
    i = 0
    while i < len(enc):
        code = enc[i]
        if code == 0:
            raise ValueError("zero in COBS data")
        i += 1
        run = enc[i : i + code - 1]
        if len(run) != code - 1 or 0 in run:
            raise ValueError("bad COBS block")
        out += run
        i += code - 1
        if code != 255 and i < len(enc):
            out.append(0)
    return bytes(out)


def frame(ftype: int, data: bytes) -> bytes:
    raw = bytes([ftype]) + data
    return cobs_encode(raw + struct.pack("<I", zlib.crc32(raw))) + b"\x00"


def unframe(enc: bytes) -> tuple[int, bytes] | None:
    try:
        raw = cobs_decode(enc)
    except ValueError:
        return None
    if len(raw) < 5 or struct.unpack("<I", raw[-4:])[0] != zlib.crc32(raw[:-4]):
        return None
    return raw[0], raw[1:-4]


class Link(Protocol):
    def send(self, pdu: bytes) -> None: ...

    def recv(self, timeout: float) -> bytes | None: ...

    def close(self) -> None: ...


class UartLink:
    """COBS frames over a byte stream. Text the application prints between
    frames, and log and banner frames, are kept in .text and .events."""

    def __init__(self, stream: socket.socket | object) -> None:
        self._s = stream
        self._buf = bytearray()
        self.text = bytearray()
        self.events: list[tuple[int, bytes]] = []
        self.discards = 0

    @classmethod
    def tcp(cls, host: str, port: int, retries: int = 50) -> UartLink:
        for _ in range(retries):
            try:
                s = socket.create_connection((host, port), timeout=1.0)
                return cls(s)
            except OSError:
                time.sleep(0.2)
        raise ConnectionError(f"cannot connect to {host}:{port}")

    @classmethod
    def serial(cls, port: str, baud: int = 115200, wait: float = 60.0) -> UartLink:
        """A serial port, or a Renode UART pty (raw, unlike its socket terminal,
        which mangled binary frames). Waits for the device node to appear."""
        import os

        import serial  # type: ignore[import-untyped]

        deadline = time.monotonic() + wait
        while not os.path.exists(port) and time.monotonic() < deadline:
            time.sleep(0.2)
        return cls(serial.Serial(port, baud, timeout=0.05))

    def _read(self, timeout: float) -> bytes:
        s = self._s
        if isinstance(s, socket.socket):
            s.settimeout(timeout)
            try:
                return s.recv(4096)
            except TimeoutError:
                return b""
        s.timeout = timeout  # type: ignore[attr-defined]
        return bytes(s.read(4096))  # type: ignore[attr-defined]

    def _write(self, data: bytes) -> None:
        s = self._s
        if isinstance(s, socket.socket):
            s.sendall(data)
        else:
            s.write(data)  # type: ignore[attr-defined]

    def send(self, pdu: bytes) -> None:
        self._write(frame(TYPE_UDS, pdu))

    def poll(self, timeout: float) -> tuple[int, bytes] | None:
        deadline = time.monotonic() + timeout
        while True:
            if 0 in self._buf:
                i = self._buf.index(0)
                chunk = bytes(self._buf[:i])
                del self._buf[: i + 1]
                if not chunk:
                    continue
                got = unframe(chunk)
                if got is None:
                    self.text += chunk  # application text or garbage
                    self.discards += 1
                    continue
                return got
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            data = self._read(min(left, 0.2))
            self._buf += data

    def recv(self, timeout: float) -> bytes | None:
        deadline = time.monotonic() + timeout
        while True:
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            got = self.poll(left)
            if got is None:
                return None
            ftype, data = got
            if ftype == TYPE_UDS:
                return data
            self.events.append(got)

    def wait_banner(self, timeout: float) -> bytes | None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            for i, (t, d) in enumerate(self.events):
                if t == TYPE_BANNER:
                    del self.events[i]  # consumed: the next call waits for the next banner
                    return d
            got = self.poll(deadline - time.monotonic())
            if got is None:
                return None
            if got[0] == TYPE_BANNER:
                return got[1]
            self.events.append(got)
        return None

    def wait_text(self, pattern: str, timeout: float) -> str | None:
        """Wait for application text matching a regex (one line). Text
        that is not framed has no delimiter, so it is searched both in
        .text and in the undelimited receive buffer. Consumed up to the
        end of the match."""
        rx = re.compile(pattern.encode())
        deadline = time.monotonic() + timeout
        while True:
            for buf in (self.text, self._buf):
                m = rx.search(buf)
                if m:
                    start = buf.rfind(b"\n", 0, m.start()) + 1
                    line = bytes(buf[start:m.end()])
                    del buf[: m.end()]
                    return line.decode(errors="replace").strip("\r\x00")
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            self._buf += self._read(min(left, 0.2))

    def close(self) -> None:
        try:
            self._s.close()  # type: ignore[attr-defined]
        except OSError:
            pass


class CanLink:
    """ISO-TP over SocketCAN (can-isotp), padding 0xCC both ways (spec s6.12.3)."""

    def __init__(self, channel: str, node_index: int = 0, functional: bool = False,
                 frame_gap_us: int = 0) -> None:
        import isotp  # type: ignore[import-untyped]

        rx = 0x7E8 + node_index
        tx = 0x7DF if functional else 0x7E0 + node_index
        self._s = isotp.socket()
        # frame_gap_us paces our consecutive frames beyond what the node's
        # flow control asks (STmin 0): only needed for the emulator, whose
        # bxCAN receive FIFO overflows when frames arrive with no emulated
        # time between them (docs/emulator-vs-hardware.md).
        if frame_gap_us:
            self._s.set_opts(txpad=0xCC, rxpad=0xCC, frame_txtime=int(frame_gap_us) * 1000)
        else:
            self._s.set_opts(txpad=0xCC, rxpad=0xCC)
        self._s.set_fc_opts(stmin=0, bs=0)
        self._s.bind(channel, isotp.Address(rxid=rx, txid=tx))

    def send(self, pdu: bytes) -> None:
        self._s.send(pdu)

    def recv(self, timeout: float) -> bytes | None:
        self._s.settimeout(timeout)
        try:
            return bytes(self._s.recv())
        except TimeoutError:
            return None

    def close(self) -> None:
        self._s.close()
