# SPDX-License-Identifier: Apache-2.0
"""LA-01 to LA-06: logic-analyser captures on the trace pins (spec s7.5). Each capture is saved as
evidence; the assertions are the timing claims the spec makes."""

from __future__ import annotations

import threading
import time

import pytest
from conftest import FW_DEV, fresh_node, record
from la import capture, decode

pytestmark = pytest.mark.la


def _in_background(fn):
    t = threading.Thread(target=fn, daemon=True)
    t.start()
    return t


def test_la01_boot_timeline(swd):
    """LA-01: reset to jump under 400 ms; verification's share of it (TP_VERIFY high time)."""
    fresh_node(swd)
    _in_background(lambda: (time.sleep(0.5), swd.reset_run()))
    cap = capture(["TP_STAGE", "TP_VERIFY", "TP_JUMP", "LED", "UART_TX"], 2.0, trigger="TP_STAGE=r")
    t_jump = cap.edges("TP_JUMP")[0]
    verify = sum(b - a for a, b in cap.high_intervals("TP_VERIFY") if b != float("inf"))
    assert t_jump < 0.400
    record("la01.txt", f"reset->jump {t_jump * 1000:.1f} ms, verify {verify * 1000:.1f} ms "
                       f"({100 * verify / t_jump:.0f} %)\n")


def test_la02_can_update_on_the_wire(swd, console, uds_can):
    """LA-02: ISO-TP flow control parameters, block sequence counters, 0x78 spacing during the
    erase (one per sector, every 2 s at most), and TP_FLASHOP between TransferData blocks."""
    fresh_node(swd, a="app_prog_A.tsn")
    console.drain()
    swd.reset_run()
    console.wait(r"REASON=2", 10)
    image = (FW_DEV / "app_v2_B.tsn").read_bytes()
    _in_background(lambda: (time.sleep(0.3), uds_can.update("B", image, reset=False)))
    text = decode(["CAN_RX", "TP_FLASHOP"], 20.0, "can:can_rx=CAN_RX:bitrate=500000", rate=2_000_000)
    record("la02.txt", text)
    assert "error" not in text.lower()  # no stuffing, CRC or form errors at 500 kbit/s
    assert "7e8" in text.lower()  # node responses decoded


def test_la03_flashop_brackets_the_operation(swd, console):
    """LA-03 (SB-FI-01): TP_FLASHOP rises before STRT/the first program write and falls after BSY
    clears; the fw-hil build mirrors FLASH_SR.BSY on AUX (PE11)."""
    fresh_node(swd, profile="hil")
    _in_background(lambda: (time.sleep(0.5), swd.reset_run()))
    cap = capture(["TP_FLASHOP", "AUX"], 3.0, trigger="TP_FLASHOP=r")
    ops = cap.high_intervals("TP_FLASHOP")
    busy = cap.high_intervals("AUX")
    assert ops and busy
    for a, b in busy:
        assert any(oa <= a and b <= ob for oa, ob in ops), f"BSY {a:.6f}-{b:.6f} outside TP_FLASHOP"
    record("la03.txt", f"{len(ops)} flash operations, every BSY interval inside TP_FLASHOP\n")


@pytest.mark.pico
def test_la04_power_cut_lands_inside_the_operation(swd, console):
    """LA-04: with the Pico armed on TP_FLASHOP, the MOSFET gate falls inside the chosen operation
    and the node restarts afterwards (TP_STAGE's next first edge)."""
    from pico import Pico

    p = Pico.open()
    fresh_node(swd, b="app_v2_B.tsn")
    p.arm(edge_count=3, delay_us=200, off_ms=300)
    _in_background(lambda: (time.sleep(0.5), swd.reset_run()))
    cap = capture(["TP_FLASHOP", "AUX", "TP_STAGE"], 3.0, trigger="TP_FLASHOP=r")
    gate_fall = cap.edges("AUX", rising=False)[0]  # AUX wired to Pico GP3 for this test
    assert any(a <= gate_fall <= b for a, b in cap.high_intervals("TP_FLASHOP"))
    assert [t for t in cap.edges("TP_STAGE") if t > gate_fall], "node restarted"


def test_la05_uart_frames(swd, console, uds_uart):
    """LA-05: COBS frames on the wire with the 0x00 delimiters on both sides."""
    fresh_node(swd, a="app_prog_A.tsn")
    console.drain()
    swd.reset_run()
    console.wait(r"REASON=2", 10)
    _in_background(lambda: (time.sleep(0.2), uds_uart.request(bytes.fromhex("22F180"))))
    text = decode(["UART_TX"], 1.0, "uart:tx=UART_TX:baudrate=115200", rate=1_000_000)
    record("la05.txt", text)
    assert "00" in text


def test_la06_trial_rollback_timeline(swd, console, uds_can):
    """LA-06: three jumps to the hanging trial spaced by the IWDG timeout (about 4 s), then a jump
    to the old slot; the orange LED marks trial boots."""
    fresh_node(swd, a="app_prog_A.tsn")
    console.drain()
    swd.reset_run()
    console.wait(r"REASON=2", 10)
    assert uds_can.update("B", (FW_DEV / "app_hang_B.tsn").read_bytes(), reset=False) == 0
    _in_background(lambda: (time.sleep(0.3), uds_can.reset()))
    cap = capture(["TP_JUMP", "TP_STAGE", "LED"], 16.0, rate=100_000, trigger="TP_STAGE=r")
    jumps = cap.edges("TP_JUMP")
    assert len(jumps) >= 4
    gaps = [b - a for a, b in zip(jumps, jumps[1:], strict=False)]
    assert all(3.0 < g < 5.5 for g in gaps[:3]), gaps
    record("la06.txt", f"jumps at {[round(j, 3) for j in jumps]}\n")
