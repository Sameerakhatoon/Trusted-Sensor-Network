# SPDX-License-Identifier: Apache-2.0
"""Hardware-in-the-loop tests (Mh milestones): HIL-01 to HIL-20, LA-01 to LA-06 and the board
fault-injection campaigns FI-03 to FI-15.

Every test here needs the bench and is skipped as "pending hardware" unless TSN_HIL=1. The bench,
from spec s4 and s6.19:

  STM32F407 Discovery (MB997) with the ST-LINK/V2 on SWD   TSN_HIL_OPENOCD_CFG (board/stm32f4discovery.cfg)
  USART2 (PA2/PA3) through a 3.3 V USB-serial adapter      TSN_HIL_UART   (/dev/ttyUSB0)
  SN65HVD230 transceiver on CAN1 (PB8/PB9), USB-CAN         TSN_HIL_CAN    (can0, gs_usb/candleLight,
    adapter, 120 ohm at both ends                                           500 kbit/s, set up by root)
  8-channel logic analyser (fx2lafw) on the trace pins      TSN_HIL_LA     (fx2lafw)
    PE7 TP_FLASHOP, PE8 TP_STAGE, PE9 TP_VERIFY, PE10 TP_JUMP,
    PD12..PD15 LEDs, CAN RX, UART TX; mapping in TSN_HIL_LA_MAP
  Raspberry Pi Pico switching the board's 5 V through a     TSN_HIL_PICO   (/dev/ttyACM0)
    logic-level MOSFET (tools/fi/pico_cutter)
  test board for destructive tests (OTP, RDP, option bytes) TSN_HIL_BURN=1 (opt-in, irreversible)

Tests that write OTP or change RDP are also marked `burn` and need TSN_HIL_BURN=1 on a board that is
allowed to be used up (HIL-17 uses OTP block 15 only; HIL-19 is the burn board).
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "tsn-tester"))
sys.path.insert(0, str(ROOT / "tools" / "tsnsign"))

FW_DEV = ROOT / "build" / "fw-dev" / "firmware"
FW_PROD = ROOT / "build" / "fw-prod" / "firmware"
FW_HIL = ROOT / "build" / "fw-hil" / "firmware"
RESULTS = ROOT / "test" / "hil" / "results"

SLOT_A, SLOT_B, GOLDEN = 0x08020000, 0x08080000, 0x080E0000


def pytest_configure(config: pytest.Config) -> None:
    config.addinivalue_line("markers", "hil: needs the hardware bench")
    config.addinivalue_line("markers", "burn: irreversible (OTP, RDP); needs TSN_HIL_BURN=1")
    config.addinivalue_line("markers", "la: needs the logic analyser")
    config.addinivalue_line("markers", "pico: needs the Pico power-cut harness")


def pytest_collection_modifyitems(config: pytest.Config, items: list[pytest.Item]) -> None:
    hil = os.environ.get("TSN_HIL") == "1"
    burn = os.environ.get("TSN_HIL_BURN") == "1"
    for it in items:
        it.add_marker(pytest.mark.hil)
        if not hil:
            it.add_marker(pytest.mark.skip(reason="pending hardware"))
        elif "burn" in it.keywords and not burn:
            it.add_marker(pytest.mark.skip(reason="irreversible: set TSN_HIL_BURN=1 on a burn board"))


def _need(tool: str) -> str:
    path = shutil.which(tool)
    if path is None:
        pytest.skip(f"{tool} not installed on the bench host")
    return path


# ---------------------------------------------------------------- SWD (OpenOCD)


@dataclass
class Swd:
    """OpenOCD one-shot commands over the ST-LINK. Flashing goes through OpenOCD's own flash
    driver, never through the bootloader, so a test can always reach a known state."""

    cfg: str

    def run(self, *cmds: str, timeout: float = 60.0) -> str:
        args = [_need("openocd"), "-f", self.cfg]
        for c in cmds:
            args += ["-c", c]
        args += ["-c", "shutdown"]
        p = subprocess.run(args, capture_output=True, text=True, timeout=timeout)
        out = p.stdout + p.stderr
        if p.returncode != 0:
            raise AssertionError(f"openocd failed ({p.returncode}):\n{out[-2000:]}")
        return out

    def program(self, path: Path, addr: int | None = None) -> None:
        where = "" if addr is None else f" 0x{addr:08X}"
        self.run("init", "reset halt", f"program {path}{where} verify")

    def erase_sector(self, first: int, last: int | None = None) -> None:
        self.run("init", "reset halt", f"flash erase_sector 0 {first} {last if last is not None else first}")

    def reset_run(self) -> None:
        self.run("init", "reset run")

    def read32(self, addr: int) -> int:
        out = self.run("init", "halt", f"mdw 0x{addr:08X}")
        m = re.search(rf"0x{addr:08x}:\s+([0-9a-f]{{8}})", out, re.IGNORECASE)
        assert m, out
        return int(m.group(1), 16)

    def write32(self, addr: int, value: int) -> None:
        self.run("init", "halt", f"mww 0x{addr:08X} 0x{value:08X}")


@pytest.fixture(scope="session")
def swd() -> Swd:
    return Swd(os.environ.get("TSN_HIL_OPENOCD_CFG", "board/stm32f4discovery.cfg"))


# ---------------------------------------------------------------- UART console and UDS links


class Console:
    """USART2 at 115200: application text, and the bootloader's COBS frames (banner, UDS)."""

    def __init__(self, port: str, baud: int = 115200) -> None:
        import serial  # type: ignore[import-untyped]

        self.port = port
        self.s = serial.Serial(port, baud, timeout=0.05)
        self.buf = bytearray()

    def drain(self) -> None:
        self.s.reset_input_buffer()
        self.buf.clear()

    def wait(self, pattern: str, timeout: float = 10.0) -> str:
        rx = re.compile(pattern.encode())
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            m = rx.search(self.buf)
            if m:
                start = self.buf.rfind(b"\n", 0, m.start()) + 1
                line = bytes(self.buf[start:m.end()]).decode(errors="replace")
                del self.buf[: m.end()]
                return line.strip("\r\x00")
            self.buf += self.s.read(4096)
        raise AssertionError(f"timeout waiting for {pattern!r}; tail {bytes(self.buf[-300:])!r}")

    def close(self) -> None:
        self.s.close()


@pytest.fixture()
def console() -> Console:
    port = os.environ.get("TSN_HIL_UART", "/dev/ttyUSB0")
    if not Path(port).exists():
        pytest.skip(f"no UART adapter at {port}")
    c = Console(port)
    yield c
    c.close()


@pytest.fixture()
def uds_uart():
    from tsn_tester import UartLink, UdsClient

    port = os.environ.get("TSN_HIL_UART", "/dev/ttyUSB0")
    link = UartLink.serial(port)
    yield UdsClient(link)
    link.close()


@pytest.fixture()
def uds_can():
    from tsn_tester import CanLink, UdsClient

    chan = os.environ.get("TSN_HIL_CAN", "can0")
    if not Path(f"/sys/class/net/{chan}").exists():
        pytest.skip(f"no CAN interface {chan}")
    link = CanLink(chan, 0)  # STmin 0 as the node asks: the board must cope (emulator-vs-hardware.md)
    yield UdsClient(link)
    link.close()


# ---------------------------------------------------------------- bench state helpers


def flash_bootloader(swd: Swd, profile: str = "dev") -> None:
    fw = {"dev": FW_DEV, "prod": FW_PROD, "hil": FW_HIL}[profile]
    elf = fw / "bootloader.elf"
    if not elf.exists():
        pytest.skip(f"{elf} not built (cmake --build --preset fw-{profile})")
    swd.program(elf)


def fresh_node(swd: Swd, a: str | None = "app_v1_A.tsn", b: str | None = None,
               golden: str | None = "golden.tsn", profile: str = "dev") -> None:
    """Known state: bootloader, blank boot state store (S2, S3), images as given."""
    flash_bootloader(swd, profile)
    swd.erase_sector(2, 3)
    swd.erase_sector(5, 10)  # both slots
    fw = {"dev": FW_DEV, "prod": FW_PROD, "hil": FW_HIL}[profile]
    for name, addr in ((a, SLOT_A), (b, SLOT_B), (golden, GOLDEN)):
        if name:
            swd.program(fw / name, addr)


def record(name: str, text: str) -> Path:
    """Evidence for the milestone tables (logs, timings) under test/hil/results/."""
    RESULTS.mkdir(parents=True, exist_ok=True)
    p = RESULTS / name
    p.write_text(text)
    return p
