# SPDX-License-Identifier: Apache-2.0
"""Robot library over tsn-tester: drives the node's UDS server through the
Renode server socket terminal on USART2 (EM-07, EM-11)."""

from __future__ import annotations

import socket
import struct
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "tsn-tester"))

from tsn_tester import CanLink, NegativeResponse, UartLink, UdsClient  # noqa: E402

# Gap between our ISO-TP consecutive frames in the emulator only. Renode's
# SocketCAN bridge delivers host frames in bursts and the emulated bxCAN FIFO
# holds three: 5 ms was the smallest gap that carried 1,024-byte blocks, and
# 10 ms carried everything tried, so the suites use 10 ms for margin on a
# loaded machine (docs/emulator-vs-hardware.md). The node's own flow control
# (BS 0, STmin 0) is unchanged, and HIL-07 runs STmin 0 on the board.
CAN_GAP_US = 10000


class TsnTester:
    ROBOT_LIBRARY_SCOPE = "TEST"

    def __init__(self) -> None:
        self.link: UartLink | CanLink | None = None
        self.c: UdsClient | None = None

    def connect_uart(self, pty: str) -> None:
        """Renode UART pty terminal (raw). The server socket terminal mangled
        binary frames (docs/emulator-vs-hardware.md)."""
        self.link = UartLink.serial(pty)
        # Renode runs on virtual time and this machine is shared: allow 5 s
        # of wall time for a first response (the node itself answers in ms).
        self.c = UdsClient(self.link, p2_star=20.0, timeout=5.0)

    def connect_can(self, channel: str, node_index: int = 0, gap_us: int = CAN_GAP_US) -> None:
        """Host can-isotp socket on a vcan interface bridged into Renode
        (EM-08). Opened before the emulation starts, like the UART pty."""
        if self.link is not None:
            self.link.close()
        self.link = CanLink(channel, int(node_index), frame_gap_us=int(gap_us))
        self._channel = channel
        self._start_sniffer(channel)
        self.c = UdsClient(self.link, p2_star=20.0, timeout=5.0)

    def _start_sniffer(self, channel: str) -> None:
        """Raw CAN capture of everything on the interface, for failure
        reports (what was sent, what came back, and when)."""
        self.frames: list[tuple[float, int, bytes]] = []
        self._sniff_stop = False
        s = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
        s.bind((channel,))
        s.settimeout(0.2)

        def run() -> None:
            while not self._sniff_stop:
                try:
                    d = s.recv(16)
                except OSError:
                    continue
                cid, dlc = struct.unpack("<IB3x", d[:8])
                self.frames.append((time.monotonic(), cid & 0x7FF, d[8:8 + dlc]))
            s.close()

        threading.Thread(target=run, daemon=True).start()

    def can_trace(self, last: int = 40) -> str:
        fr = getattr(self, "frames", [])
        if not fr:
            return "no frames"
        t0 = fr[max(0, len(fr) - last)][0]
        return "\n".join(f"{t - t0:8.4f} {cid:03X} {d.hex()}" for t, cid, d in fr[-last:])

    def functional_request_silent(self, hexpdu: str, wait: float = 2.0) -> bool:
        """Send on 0x7DF; True when no node answers on the physical
        response ID within the wait (suppressPosRsp honoured)."""
        f = CanLink(self._channel, 0, functional=True)
        try:
            f.send(bytes.fromhex(hexpdu))
            return f.recv(float(wait)) is None
        finally:
            f.close()

    def request_to_node_expect_silence(self, node_index: int, hexpdu: str,
                                       wait: float = 2.0) -> bool:
        """Physical request to another node index; True when nothing
        answers on that index's response ID."""
        other = CanLink(self._channel, int(node_index))
        try:
            other.send(bytes.fromhex(hexpdu))
            return other.recv(float(wait)) is None
        finally:
            other.close()

    def disconnect(self) -> None:
        self._sniff_stop = True
        if self.link is not None:
            self.link.close()

    def _c(self) -> UdsClient:
        assert self.c is not None, "not connected"
        return self.c

    def wait_for_banner(self, timeout: float = 20.0) -> str:
        assert self.link is not None
        b = self.link.wait_banner(float(timeout))
        if b is None:
            raise AssertionError(
                f"no recovery banner; text {bytes(self.link.text)[:200]!r} "
                f"events {self.link.events[:3]!r} buf {bytes(self.link._buf)[:120]!r}")
        return b.decode(errors="replace")

    def request(self, hexpdu: str) -> str:
        """Send a raw request; return the positive response or '7Fxxyy'."""
        try:
            return self._c().request(bytes.fromhex(hexpdu)).hex().upper()
        except NegativeResponse as e:
            return f"7F{e.sid:02X}{e.nrc:02X}"

    def read_did(self, did: str) -> str:
        return self._c().read_did(int(did, 16)).hex().upper()

    def boot_state_field(self, field: str) -> str:
        return str(getattr(self._c().boot_state(), field))

    def update_slot(self, slot: str, image: str, block: int = 256) -> int:
        # 256-byte TransferData blocks: Renode's UART path lost frames longer
        # than about 500 bytes (emulator-vs-hardware.md); HIL-06 uses 1,024.
        try:
            return self._c().update(slot, Path(image).read_bytes(), reset=False, block=int(block))
        except Exception as e:
            if isinstance(self.link, CanLink):
                raise AssertionError(f"{e!r}; CAN trace:\n{self.can_trace()}") from e
            raise

    def pending_responses_seen(self) -> int:
        return self._c().pending_seen

    def wait_for_app_text(self, pattern: str, timeout: float = 30.0) -> str:
        """Application lines arrive on the same pty as UDS frames; this
        suite has no Renode terminal tester on USART2."""
        assert self.link is not None
        line = self.link.wait_text(pattern, float(timeout))
        if line is None:
            raise AssertionError(
                f"no line matching {pattern!r}; text {bytes(self.link.text)[-300:]!r} "
                f"buf {bytes(self.link._buf)[-300:]!r}")
        return line

    def ecu_reset(self) -> None:
        self._c().reset()
