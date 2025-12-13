# SPDX-License-Identifier: Apache-2.0
"""Host side of the FI-04 Pico harness (tools/fi/pico_cutter/main.py)."""

from __future__ import annotations

import os
from pathlib import Path

import pytest


class Pico:
    def __init__(self, port: str) -> None:
        import serial  # type: ignore[import-untyped]

        self.s = serial.Serial(port, 115200, timeout=40)

    @classmethod
    def open(cls) -> Pico:
        port = os.environ.get("TSN_HIL_PICO", "/dev/ttyACM0")
        if not Path(port).exists():
            pytest.skip(f"no Pico harness at {port}")
        return cls(port)

    def cmd(self, line: str) -> str:
        self.s.write((line + "\n").encode())
        while True:
            r = self.s.readline().decode(errors="replace").strip()
            if r.startswith(("OK", "ERR")):
                if r.startswith("ERR"):
                    raise AssertionError(f"pico: {r}")
                return r

    def power(self, on: bool) -> None:
        self.cmd(f"PWR {1 if on else 0}")

    def arm(self, edge_count: int, delay_us: int, off_ms: int) -> None:
        """Non-blocking: the answer is read by wait_cut()."""
        self.s.write(f"ARM {edge_count} {delay_us} {off_ms}\n".encode())

    def rand_cut(self, lo_us: int, hi_us: int, off_ms: int) -> None:
        self.s.write(f"RAND {lo_us} {hi_us} {off_ms}\n".encode())

    def wait_cut(self) -> str:
        while True:
            r = self.s.readline().decode(errors="replace").strip()
            if r.startswith("OK CUT") or r.startswith("ERR"):
                return r
