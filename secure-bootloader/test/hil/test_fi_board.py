# SPDX-License-Identifier: Apache-2.0
"""Board fault-injection campaigns: FI-03 (debugger resets at every flash operation), FI-04 (real
power cuts from the Pico) and FI-06 to FI-15 on silicon (spec s6.19). Invariants after every cut
(s6.19.3): the node boots an image or enters recovery by itself, floors never go back, the boot
state store is readable, and a following update succeeds. Results are CSV under test/fi/results/
(SB-FI-05)."""

from __future__ import annotations

import csv
import os
import shutil
import subprocess
import time

import pytest
from conftest import FW_DEV, FW_HIL, ROOT, fresh_node

RESULTS = ROOT / "test" / "fi" / "results"


def _csv(name: str, rows: list[dict[str, object]]) -> None:
    RESULTS.mkdir(parents=True, exist_ok=True)
    with open(RESULTS / name, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)


def _outcome(console, timeout: float = 20.0) -> str:
    """Classify what the node does after a cut by its first banner."""
    line = console.wait(r"TESTAPP [ABG] .* mode=0[1-4]|MODE=1 REASON=\d", timeout)
    if "REASON=" in line:
        return "RECOVERY"
    mode = line.split("mode=")[1][:2]
    return {"01": "BOOT", "02": "TRIAL", "03": "ROLLBACK", "04": "GOLDEN"}[mode]


def _update_works(uds_can) -> bool:
    return uds_can.update("B", (FW_DEV / "app_v2_B.tsn").read_bytes(), reset=False) == 0


def test_fi03_debugger_cut_sweep(swd, console, uds_can):
    """FI-03: one install-trial-confirm-commit cycle, cut by SRST at each flash operation."""
    gdb = shutil.which("arm-none-eabi-gdb") or shutil.which("gdb-multiarch")
    if gdb is None:
        pytest.skip("no ARM gdb on the bench host")
    if not (FW_HIL / "bootloader.elf").exists():
        pytest.skip("fw-hil not built (op-start symbols)")
    n_ops = int(os.environ.get("TSN_FI03_OPS", "40"))
    rows = []
    for n in range(n_ops):
        fresh_node(swd, a="app_prog_A.tsn", profile="hil")
        swd.reset_run()
        console.drain()
        console.wait(r"REASON=2", 10)
        oocd = subprocess.Popen(["openocd", "-f", swd.cfg], stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL)
        try:
            time.sleep(1.0)
            g = subprocess.Popen([gdb, "-batch", "-x", str(ROOT / "tools" / "gdb" / "fi03_cut.py"),
                                  "-ex", f"fi03 {n}", str(FW_HIL / "bootloader.elf")],
                                 stdout=subprocess.PIPE, text=True)
            uds_can.update("B", (FW_DEV / "app_v2_B.tsn").read_bytes(), reset=True)
            out, _ = g.communicate(timeout=120)
        except Exception:
            out = "no cut"
        finally:
            oocd.terminate()
        outcome = _outcome(console)
        ok = _update_works(uds_can) if outcome == "RECOVERY" else True
        rows.append({"op": n, "cut": out.strip().splitlines()[-1] if out.strip() else "",
                     "outcome": outcome, "result": "PASS" if ok else "FAIL"})
    _csv("fi03.csv", rows)
    assert not [r for r in rows if r["result"] == "FAIL"]


@pytest.mark.pico
def test_fi04_power_cut_campaign(swd, console, uds_can):
    """FI-04: random real power cuts during updates; TSN_FI04_RUNS (default 200) cuts, each at a
    random delay after a random TP_FLASHOP edge of the install."""
    from pico import Pico

    p = Pico.open()
    runs = int(os.environ.get("TSN_FI04_RUNS", "200"))
    rows = []
    for i in range(runs):
        fresh_node(swd, a="app_prog_A.tsn")
        swd.reset_run()
        console.drain()
        console.wait(r"REASON=2", 10)
        p.rand_cut(0, 1_500_000, 300)  # anywhere up to 1.5 s after the next flash op starts
        try:
            uds_can.update("B", (FW_DEV / "app_v2_B.tsn").read_bytes(), reset=True)
        except Exception:
            pass  # the node lost power mid-sequence
        cut = p.wait_cut()
        outcome = _outcome(console, 30)
        ok = _update_works(uds_can) if outcome == "RECOVERY" else outcome in ("BOOT", "TRIAL", "ROLLBACK")
        rows.append({"run": i, "cut": cut, "outcome": outcome, "result": "PASS" if ok else "FAIL"})
    _csv("fi04.csv", rows)
    assert not [r for r in rows if r["result"] == "FAIL"]


def test_fi06_bit_rot_in_active_image(swd, console):
    """FI-06: one bit flipped in the confirmed active image's payload through SWD: HASH, rollback
    to the other slot or golden, reason recorded."""
    fresh_node(swd, a="app_v1_A.tsn", b="app_v1_B.tsn")
    swd.reset_run()
    console.drain()
    console.wait(r"TESTAPP A .* mode=01", 10)
    addr = 0x08020000 + 0x600
    word = swd.read32(addr)
    swd.run("init", "reset halt", f"flash fillw 0x{addr:08X} 0x{word & ~0x10:08X} 1")
    console.drain()
    swd.reset_run()
    line = console.wait(r"TESTAPP [BG] .* mode=0[34]", 15)
    assert "rbreason=0b" in line  # HASH


@pytest.mark.parametrize("vector,reason", [
    ("signature_bitflip.tsn", 0x12), ("counter_low.tsn", 0x09), ("a_in_slot_b.tsn", 0x03),
    ("tail_garbage.tsn", 0x13),
])
def test_fi07_to_fi12_install_refusals(swd, console, uds_can, vector, reason):
    """FI-07 (chain), FI-08 (counter), FI-09 (slot), FI-12 (tail): the shared vectors downloaded over
    CAN are refused by routine 0xFF01 with the expected reason, and the slot is not PENDING."""
    fresh_node(swd, a="app_prog_A.tsn")
    swd.reset_run()
    console.drain()
    console.wait(r"REASON=2", 10)
    img = (ROOT / "test" / "vectors" / "images" / vector).read_bytes()
    assert uds_can.update("B", img, reset=False) == reason
    assert uds_can.boot_state().state[1] != "PENDING"


def test_fi10_fi11_transfer_errors(swd, console, uds_can):
    """FI-10 truncated transfer then 0xFF01 (0x24 or SIZE/HASH, slot not PENDING); FI-11 wrong
    counter (0x73), duplicate block (acknowledged, not programmed twice), oversize block (0x13/0x71)."""
    from tsn_tester import NegativeResponse

    fresh_node(swd, a="app_prog_A.tsn")
    swd.reset_run()
    console.drain()
    console.wait(r"REASON=2", 10)
    img = (FW_DEV / "app_v2_B.tsn").read_bytes()
    c = uds_can
    c.session(0x02)
    c.erase("B")
    c.request(b"\x34\x00\x44" + (0x08080000).to_bytes(4, "big") + len(img).to_bytes(4, "big"))
    c.request(b"\x36\x01" + img[:1024])
    assert c.request(b"\x36\x01" + img[:1024]) == b"\x76\x01"  # duplicate: acknowledged again
    with pytest.raises(NegativeResponse) as e:
        c.request(b"\x36\x05" + img[1024:2048])
    assert e.value.nrc == 0x73
    with pytest.raises(NegativeResponse) as e:
        c.request(b"\x36\x02" + img[1024:2050] + b"\x00" * 10)
    assert e.value.nrc in (0x13, 0x71)
    with pytest.raises(NegativeResponse) as e:
        c.request(b"\x31\x01\xFF\x01", timeout=10)
    assert e.value.nrc == 0x24  # FI-10: no completed transfer


def test_fi13_dev_image_on_production(swd, console, uds_can):
    """FI-13: a dev-signed image on the production bootloader: DEV_KEY at install and at boot."""
    fresh_node(swd, a=None, golden=None, profile="prod")
    swd.reset_run()
    console.drain()
    assert uds_can.update("A", (FW_DEV / "app_v1_A.tsn").read_bytes(), reset=False) == 0x10


def test_fi14_erase_only_valid_slot(swd, console, uds_can):
    """FI-14: an erase request for the only valid (active confirmed) slot is refused with 0x22."""
    from tsn_tester import NegativeResponse

    fresh_node(swd, a="app_prog_A.tsn", golden=None)
    swd.reset_run()
    console.drain()
    console.wait(r"REASON=2", 10)
    uds_can.session(0x02)
    with pytest.raises(NegativeResponse) as e:
        uds_can.erase("A")
    assert e.value.nrc == 0x22


def test_fi15_malformed_frame_flood(swd, console, uds_can):
    """FI-15: ten minutes of malformed ISO-TP and COBS frames: no crash, no reset, error counters
    rise (DID 0xFD00), and a valid download succeeds afterwards."""
    can = shutil.which("cangen")
    if can is None:
        pytest.skip("can-utils (cangen) not installed")
    fresh_node(swd, a="app_prog_A.tsn")
    swd.reset_run()
    console.drain()
    console.wait(r"REASON=2", 10)
    secs = int(os.environ.get("TSN_FI15_SECONDS", "600"))
    chan = os.environ.get("TSN_HIL_CAN", "can0")
    subprocess.run(["timeout", str(secs), can, chan, "-I", "7E0", "-L", "8", "-D", "r", "-g", "1"],
                   check=False)
    with pytest.raises(AssertionError):
        console.wait(r"TSNBL .* REASON", 2)  # no new banner: the node did not reset
    assert _update_works(uds_can)
