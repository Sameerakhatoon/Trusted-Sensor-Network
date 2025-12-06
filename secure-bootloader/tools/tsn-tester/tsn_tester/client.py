# SPDX-License-Identifier: Apache-2.0
"""Minimal UDS client implementing docs/uds-contract.md: P2/P2* handling
with 0x78, the full programming sequence, and the bootloader DIDs. Used by
this repo's Renode suites (EM-07, EM-08, EM-11) and HIL tests; repo 4's
gateway implements the same contract on its own."""

from __future__ import annotations

import struct
import time
import zlib
from dataclasses import dataclass

from .links import Link

P2 = 0.05
P2_STAR = 5.0

NRC_NAMES = {
    0x11: "serviceNotSupported", 0x12: "subFunctionNotSupported", 0x13: "incorrectLength",
    0x22: "conditionsNotCorrect", 0x24: "requestSequenceError", 0x31: "requestOutOfRange",
    0x33: "securityAccessDenied", 0x35: "invalidKey", 0x36: "exceededNumberOfAttempts",
    0x37: "requiredTimeDelayNotExpired", 0x70: "uploadDownloadNotAccepted",
    0x71: "transferDataSuspended", 0x72: "generalProgrammingFailure",
    0x73: "wrongBlockSequenceCounter", 0x78: "responsePending",
    0x7F: "serviceNotSupportedInActiveSession", 0x93: "voltageTooLow",
}

SLOTS = {"A": (0x08020000, 0x60000), "B": (0x08080000, 0x60000), "golden": (0x080E0000, 0x20000)}
STATE = {0xFF: "EMPTY", 0x5A: "PENDING", 0x3C: "TRIAL", 0xA5: "CONFIRMED", 0x00: "BAD"}


class NegativeResponse(Exception):
    def __init__(self, sid: int, nrc: int) -> None:
        super().__init__(f"7F {sid:02X} {nrc:02X} ({NRC_NAMES.get(nrc, '?')})")
        self.sid = sid
        self.nrc = nrc


class NoResponse(Exception):
    pass


@dataclass
class BootState:
    mode: int
    active: int
    running: int
    state: tuple[str, str, str]
    attempts: int
    last_reason: int
    versions: tuple[int, int, int]
    sec_floor: int
    key_serial_floor: int
    root_revoked: int
    flags: int
    seq: int

    @staticmethod
    def parse(d: bytes) -> BootState:
        if len(d) != 32:
            raise ValueError("DID 0xFD00 must be 32 bytes")
        va, vb, vg, floor = struct.unpack(">IIII", d[8:24])
        ksf, = struct.unpack(">H", d[24:26])
        seq, = struct.unpack(">I", d[28:32])
        return BootState(d[0], d[1], d[2], (STATE.get(d[3], "?"), STATE.get(d[4], "?"),
                                            STATE.get(d[5], "?")),
                         d[6], d[7], (va, vb, vg), floor, ksf, d[26], d[27], seq)


class UdsClient:
    def __init__(self, link: Link, p2_star: float = P2_STAR, retries: int = 2,
                 timeout: float = 1.0) -> None:
        self.link = link
        self.p2_star = p2_star
        self.retries = retries
        self.timeout = timeout  # wait for a first response (raise it for emulators)
        self.pending_seen = 0
        self.stale = 0

    def request(self, pdu: bytes, suppress: bool = False, timeout: float | None = None) -> bytes:
        """Send a request and return the positive response; handles 0x78."""
        for attempt in range(self.retries + 1):
            self.link.send(pdu)
            if suppress:
                return b""
            wait = timeout if timeout is not None else self.timeout
            while True:
                rsp = self.link.recv(wait)
                if rsp is None:
                    break  # lost: retry like on CAN (ADR-09)
                if len(rsp) >= 3 and rsp[0] == 0x7F and rsp[1] == pdu[0]:
                    if rsp[2] == 0x78:
                        self.pending_seen += 1
                        wait = self.p2_star  # SB-UDS-04
                        continue
                    raise NegativeResponse(rsp[1], rsp[2])
                if rsp and rsp[0] == pdu[0] + 0x40:
                    # A late answer to an earlier, retried request is dropped:
                    # TransferData answers carry the block counter.
                    if pdu[0] == 0x36 and (len(rsp) < 2 or rsp[1] != pdu[1]):
                        self.stale += 1
                        continue
                    return rsp
                self.stale += 1  # anything else unexpected: keep waiting
            if attempt == self.retries:
                raise NoResponse(f"no response to {pdu[:4].hex()}")
        raise NoResponse("unreachable")

    def session(self, s: int) -> bytes:
        return self.request(bytes([0x10, s]))

    def tester_present(self) -> None:
        self.request(b"\x3E\x80", suppress=True)

    def read_did(self, did: int) -> bytes:
        rsp = self.request(bytes([0x22, did >> 8, did & 0xFF]))
        return rsp[3:]

    def boot_state(self) -> BootState:
        return BootState.parse(self.read_did(0xFD00))

    def reset(self) -> None:
        self.request(b"\x11\x01")

    def erase(self, slot: str) -> None:
        base, size = SLOTS[slot]
        self.request(b"\x31\x01\xFF\x00\x44" + struct.pack(">II", base, size), timeout=self.p2_star)

    def download(self, slot: str, image: bytes, block: int = 1024) -> int:
        """34 / 36 / 37 for one image. Returns the CRC the node reported."""
        base, _ = SLOTS[slot]
        rsp = self.request(b"\x34\x00\x44" + struct.pack(">II", base, len(image)))
        if rsp != b"\x74\x20\x04\x02":
            raise RuntimeError(f"unexpected RequestDownload response {rsp.hex()}")
        bsc = 1
        for off in range(0, len(image), block):
            r = self.request(bytes([0x36, bsc]) + image[off : off + block])
            if r != bytes([0x76, bsc]):
                raise RuntimeError(f"bad TransferData response {r.hex()}")
            bsc = (bsc + 1) & 0xFF
        r = self.request(b"\x37")
        crc, = struct.unpack(">I", r[1:5])
        if crc != zlib.crc32(image):
            raise RuntimeError(f"CRC mismatch: node {crc:08x}, local {zlib.crc32(image):08x}")
        return crc

    def check(self) -> int:
        rsp = self.request(b"\x31\x01\xFF\x01", timeout=self.p2_star)
        return rsp[4]

    def update(self, slot: str, image: bytes, reset: bool = True, block: int = 1024) -> int:
        """Steps 5 to 12 of the normal update sequence (contract section 5)."""
        self.session(0x02)
        self.erase(slot)
        self.download(slot, image, block)
        reason = self.check()
        if reason == 0 and reset:
            self.reset()
        return reason

    def wait_for(self, predicate, timeout: float, poll: float = 0.5) -> BootState:  # type: ignore[no-untyped-def]
        deadline = time.monotonic() + timeout
        last = None
        while time.monotonic() < deadline:
            try:
                last = self.boot_state()
                if predicate(last):
                    return last
            except (NoResponse, NegativeResponse):
                pass
            time.sleep(poll)
        raise TimeoutError(f"condition not met, last state {last}")
