# SPDX-License-Identifier: Apache-2.0
"""Robot library over tsn-tester: drives the node's UDS server through the
Renode server socket terminal on USART2 (EM-07, EM-11)."""

from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "tsn-tester"))

from tsn_tester import NegativeResponse, UartLink, UdsClient  # noqa: E402


class TsnTester:
    ROBOT_LIBRARY_SCOPE = "TEST"

    def __init__(self) -> None:
        self.link: UartLink | None = None
        self.c: UdsClient | None = None

    def connect_uart(self, pty: str) -> None:
        """Renode UART pty terminal (raw). The server socket terminal mangled
        binary frames (docs/emulator-vs-hardware.md)."""
        self.link = UartLink.serial(pty)
        # Renode runs on virtual time and this machine is shared: allow 5 s
        # of wall time for a first response (the node itself answers in ms).
        self.c = UdsClient(self.link, p2_star=20.0, timeout=5.0)

    def disconnect(self) -> None:
        if self.link is not None:
            self.link.close()

    def _c(self) -> UdsClient:
        assert self.c is not None, "not connected"
        return self.c

    def wait_for_banner(self, timeout: float = 20.0) -> str:
        assert self.link is not None
        b = self.link.wait_banner(float(timeout))
        if b is None:
            raise AssertionError(f"no recovery banner; text {bytes(self.link.text)[:200]!r} events {self.link.events[:3]!r} buf {bytes(self.link._buf)[:120]!r}")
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
        return self._c().update(slot, Path(image).read_bytes(), reset=False, block=int(block))

    def pending_responses_seen(self) -> int:
        return self._c().pending_seen

    def wait_for_app_text(self, pattern: str, timeout: float = 30.0) -> str:
        """Application lines arrive on the same pty as UDS frames; this
        suite has no Renode terminal tester on USART2."""
        assert self.link is not None
        line = self.link.wait_text(pattern, float(timeout))
        if line is None:
            raise AssertionError(f"no line matching {pattern!r}; text {bytes(self.link.text)[-300:]!r} buf {bytes(self.link._buf)[-300:]!r}")
        return line

    def ecu_reset(self) -> None:
        self._c().reset()
