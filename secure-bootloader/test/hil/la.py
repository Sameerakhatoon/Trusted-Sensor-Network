# SPDX-License-Identifier: Apache-2.0
"""Logic-analyser capture through sigrok-cli (fx2lafw class 8-channel analysers) and the small
amount of edge arithmetic the LA tests need. Channel mapping: TSN_HIL_LA_MAP, default below."""

from __future__ import annotations

import csv
import io
import os
import shutil
import subprocess
from dataclasses import dataclass

import pytest

DEFAULT_MAP = "D0=TP_FLASHOP,D1=TP_STAGE,D2=TP_VERIFY,D3=TP_JUMP,D4=LED,D5=CAN_RX,D6=UART_TX,D7=AUX"


def channel_map() -> dict[str, str]:
    raw = os.environ.get("TSN_HIL_LA_MAP", DEFAULT_MAP)
    return {name: ch for ch, name in (p.split("=") for p in raw.split(","))}


@dataclass
class Capture:
    rate: int
    names: list[str]
    samples: list[tuple[int, ...]]

    def edges(self, name: str, rising: bool = True) -> list[float]:
        """Edge times in seconds."""
        i = self.names.index(name)
        out = []
        prev = self.samples[0][i]
        for n, s in enumerate(self.samples[1:], 1):
            v = s[i]
            if v != prev and (v == 1) == rising:
                out.append(n / self.rate)
            prev = v
        return out

    def high_intervals(self, name: str) -> list[tuple[float, float]]:
        r, f = self.edges(name, True), self.edges(name, False)
        return [(a, next((b for b in f if b > a), float("inf"))) for a in r]


def capture(names: list[str], seconds: float, rate: int = 4_000_000,
            trigger: str | None = None) -> Capture:
    """Capture the named signals; trigger like 'TP_STAGE=r' (rising)."""
    tool = shutil.which("sigrok-cli")
    if tool is None:
        pytest.skip("sigrok-cli not installed on the bench host")
    m = channel_map()
    chans = ",".join(f"{m[n]}={n}" for n in names)
    driver = os.environ.get("TSN_HIL_LA", "fx2lafw")
    args = [tool, "-d", driver, "-C", chans, "-c", f"samplerate={rate}",
            "--time", f"{int(seconds * 1000)}ms", "-O", "csv:label=channel:header=false"]
    if trigger:
        args += ["-t", trigger]
    p = subprocess.run(args, capture_output=True, text=True, timeout=seconds + 30)
    if p.returncode != 0:
        raise AssertionError(p.stderr[-1000:])
    rows = [tuple(int(x) for x in r) for r in csv.reader(io.StringIO(p.stdout)) if r and r[0].isdigit()]
    return Capture(rate, names, rows)


def decode(names: list[str], seconds: float, decoder: str, rate: int = 4_000_000,
           trigger: str | None = None) -> str:
    """Run a sigrok protocol decoder (for example 'can:can_rx=CAN_RX:bitrate=500000' or
    'uart:tx=UART_TX:baudrate=115200') and return its annotation text."""
    tool = shutil.which("sigrok-cli")
    if tool is None:
        pytest.skip("sigrok-cli not installed on the bench host")
    m = channel_map()
    chans = ",".join(f"{m[n]}={n}" for n in names)
    args = [tool, "-d", os.environ.get("TSN_HIL_LA", "fx2lafw"), "-C", chans,
            "-c", f"samplerate={rate}", "--time", f"{int(seconds * 1000)}ms", "-P", decoder]
    if trigger:
        args += ["-t", trigger]
    p = subprocess.run(args, capture_output=True, text=True, timeout=seconds + 30)
    if p.returncode != 0:
        raise AssertionError(p.stderr[-1000:])
    return p.stdout
