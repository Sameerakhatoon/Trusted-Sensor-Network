"""Hardware-in-the-loop fixtures (spec 7.3 to 7.6).

Every test in tests/hil needs the STM32F407G-DISC1 on the bench: CANable
(SocketCAN, `can0` at 500 kbit/s) wired to the node's SN65HVD230, CP2102 on
USART2, ST-LINK for OpenOCD, the FX2 logic analyzer for T-LA, a DMM in JP1
for T-PWR. They are skipped with the reason "pending hardware" unless
RI_HIL=1. Each run writes hil-logs/<date>-<commit>-<test>.log with the board
revision and tool versions (TA-TRC-05 style traceability).

Environment: RI_HIL=1, RI_CAN=can0, RI_SERIAL=/dev/ttyUSB0, RI_BOARD_REV=C,
RI_NODE=1, RI_ELF_A / RI_ELF_B (signed images from repo 2's tool).
"""
import datetime
import os
import subprocess
import sys

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "candefs"))
sys.path.insert(0, os.path.join(ROOT, "tools", "logdec"))
sys.path.insert(0, os.path.join(ROOT, "tools", "trace"))

HIL = os.environ.get("RI_HIL") == "1"


def pytest_configure(config):
    config.addinivalue_line("markers", "hil: needs the board (pending hardware)")
    config.addinivalue_line("markers", "la: needs the logic analyzer")
    config.addinivalue_line("markers", "power: needs the DMM in JP1 or the PPK2")


def pytest_collection_modifyitems(config, items):
    if HIL:
        return
    skip = pytest.mark.skip(reason="pending hardware")
    for item in items:
        item.add_marker(skip)


def git_commit():
    try:
        return subprocess.run(["git", "-C", ROOT, "rev-parse", "--short", "HEAD"],
                              capture_output=True, text=True).stdout.strip()
    except OSError:
        return "unknown"


@pytest.fixture
def hil_log(request):
    """Append-only log for this test under hil-logs/."""
    d = os.path.join(ROOT, "hil-logs")
    os.makedirs(d, exist_ok=True)
    name = f"{datetime.date.today()}-{git_commit()}-{request.node.name}.log"
    fh = open(os.path.join(d, name), "a")
    fh.write(f"board revision {os.environ.get('RI_BOARD_REV', '?')}, "
             f"python {sys.version.split()[0]}\n")
    yield fh
    fh.close()


@pytest.fixture
def node_number():
    return int(os.environ.get("RI_NODE", "1"))


@pytest.fixture
def bus():
    import can
    b = can.Bus(interface="socketcan", channel=os.environ.get("RI_CAN", "can0"), bitrate=500000)
    yield b
    b.shutdown()


@pytest.fixture
def console():
    import serial
    s = serial.Serial(os.environ.get("RI_SERIAL", "/dev/ttyUSB0"), 115200, timeout=0.5)
    yield s
    s.close()


@pytest.fixture
def uds_client(node_number):
    """udsoncan client over the kernel's can-isotp socket (the same stack
    repo 4's gateway uses)."""
    import isotp
    import udsoncan
    from udsoncan.client import Client
    from udsoncan.connections import IsoTPSocketConnection
    i = node_number - 1
    addr = isotp.Address(isotp.AddressingMode.Normal_11bits, txid=0x7E0 + i, rxid=0x7E8 + i)
    conn = IsoTPSocketConnection(os.environ.get("RI_CAN", "can0"), addr)
    cfg = dict(udsoncan.configs.default_client_config)
    cfg["p2_timeout"] = 1.0
    cfg["p2_star_timeout"] = 6.0
    cfg["data_identifiers"] = {d: udsoncan.DidCodec for d in range(0xF180, 0xFE00)}
    with Client(conn, config=cfg) as c:
        yield c


def flash(elf):
    """Program an image with OpenOCD over the on-board ST-LINK."""
    subprocess.run(["openocd", "-f", "board/stm32f4discovery.cfg", "-c",
                    f"program {elf} verify reset exit"], check=True)


def openocd_reset():
    subprocess.run(["openocd", "-f", "board/stm32f4discovery.cfg", "-c", "init; reset run; exit"],
                   check=True)
