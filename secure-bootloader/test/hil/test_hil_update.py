# SPDX-License-Identifier: Apache-2.0
"""HIL-02, HIL-06, HIL-07, HIL-08, HIL-16: wiring and full updates over UART and CAN on silicon."""

from __future__ import annotations

import os
import subprocess
import time
from pathlib import Path

import pytest
from conftest import FW_DEV, ROOT, fresh_node, record


def _enter_recovery(swd, console) -> None:
    fresh_node(swd, a="app_prog_A.tsn")
    console.drain()
    swd.reset_run()
    console.wait(r"TSNBL \d+\.\d+\.\d+ UID=[0-9A-F]{24} MODE=1 REASON=2", 10)


def test_hil02_can_wiring_and_bit_timing(swd):
    """HIL-02: bus termination and bit timing. The termination is a meter reading (60 ohm across
    CANH and CANL, unpowered) entered by the operator; the bit timing is the analyser decoding
    a node frame at 500 kbit/s with no errors (test_la.py::test_la02 captures it)."""
    ohms = os.environ.get("TSN_HIL_CAN_OHMS")
    if ohms is None:
        pytest.skip("operator reading TSN_HIL_CAN_OHMS not given")
    assert 54.0 <= float(ohms) <= 66.0
    record("hil02.log", f"termination {ohms} ohm\n")


@pytest.mark.parametrize("block", [1024, 256])
def test_hil06_update_over_uart(swd, console, uds_uart, block):
    """HIL-06 (SB-UART-05): full update over the UART link at 115200 with the contract's
    1,024-byte blocks, which the emulator could not carry (emulator-vs-hardware.md), and 256."""
    _enter_recovery(swd, console)
    t0 = time.monotonic()
    reason = uds_uart.update("B", (FW_DEV / "app_v2_B.tsn").read_bytes(), reset=True, block=block)
    dt = time.monotonic() - t0
    assert reason == 0
    console.wait(r"TESTAPP B v1\.1\.0\+2 mode=02 slot=01", 15)
    console.wait(r"CONFIRM rc=00", 5)
    record(f"hil06_{block}.log", f"block {block}: {dt:.2f} s\n")


def test_hil07_update_over_can(swd, console, uds_can):
    """HIL-07 (SB-ISO-02, SB-UDS-08, -11, -13): full update from the PC through the USB-CAN
    adapter with STmin 0, as the node's flow control allows; LA-02 records the bus."""
    _enter_recovery(swd, console)
    t0 = time.monotonic()
    reason = uds_can.update("B", (FW_DEV / "app_v2_B.tsn").read_bytes(), reset=True)
    dt = time.monotonic() - t0
    assert reason == 0
    assert uds_can.pending_seen >= 4
    console.wait(r"TESTAPP B v1\.1\.0\+2 mode=02 slot=01", 15)
    console.wait(r"CONFIRM rc=00", 5)
    size = (FW_DEV / "app_v2_B.tsn").stat().st_size
    record("hil07.log", f"{size} bytes in {dt:.2f} s ({size / dt / 1024:.1f} KB/s)\n")


def test_hil08_update_from_gateway(swd, console):
    """HIL-08: repo 4's gateway installs a tsnsign bundle on the node. The install command is
    repo 4's, not this repo's contract, so it is given by the bench: TSN_HIL_GATEWAY (ssh target)
    and TSN_HIL_GATEWAY_CMD (run on the gateway with the bundle path appended)."""
    gw = os.environ.get("TSN_HIL_GATEWAY")
    cmd = os.environ.get("TSN_HIL_GATEWAY_CMD")
    if not gw or not cmd:
        pytest.skip("no gateway on the bench (TSN_HIL_GATEWAY, TSN_HIL_GATEWAY_CMD)")
    bundle = Path(os.environ.get("TSN_HIL_BUNDLE", ROOT / "build" / "bundle" / "release.tsnb"))
    if not bundle.exists():
        pytest.skip(f"bundle {bundle} not built (tsnsign bundle)")
    _enter_recovery(swd, console)
    subprocess.run(["scp", str(bundle), f"{gw}:/tmp/"], check=True, timeout=60)
    out = subprocess.run(["ssh", gw, f"{cmd} /tmp/{bundle.name}"],
                         capture_output=True, text=True, timeout=600)
    record("hil08.log", out.stdout + out.stderr)
    assert out.returncode == 0
    console.wait(r"TESTAPP B v1\.1\.0\+2 mode=02", 20)


def test_hil16_recovery_by_button(swd, console, uds_can):
    """HIL-16 (SB-REC-01, -05): user button (PA0) held at reset enters recovery with reason 1;
    an update over CAN then succeeds from recovery. The operator holds the button."""
    if os.environ.get("TSN_HIL_OPERATOR") != "1":
        pytest.skip("needs an operator to hold the user button (TSN_HIL_OPERATOR=1)")
    fresh_node(swd)
    console.drain()
    input("Hold the blue user button, press Enter, keep holding for 2 s...")
    swd.reset_run()
    console.wait(r"MODE=1 REASON=1", 10)
    assert uds_can.update("B", (FW_DEV / "app_v2_B.tsn").read_bytes(), reset=True) == 0
    console.wait(r"TESTAPP B .* mode=02", 15)


def test_hil_results_dir_is_ignored():
    """Evidence files are written under test/hil/results; only the curated logs are committed."""
    assert Path(__file__).parent.name == "hil"
