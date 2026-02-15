"""Renode tests of the product image (spec 7.2): the board build of slot A,
unchanged, on Renode's STM32F4 Discovery model.

T-RENODE-01: boots, all tasks start, telemetry frames appear on CAN with the
contract's IDs, counters and CRCs. The CAN controller's transmit event is
hooked from Renode's Python console and written to a file, then checked
with tools/candefs/node_defs.py.

Run: python3 -m pytest tests/renode/test_node_renode.py (needs renode and a
built build/stm32f407).
@verifies FW-OS-01 FW-CAN-01 FW-CAN-03 FW-ACC-01 FW-ENV-01
"""
import os
import shutil
import subprocess
import sys
import tempfile

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ELF = os.path.join(ROOT, "build", "stm32f407", "app", "node_slotA.elf")
R1 = os.path.join(ROOT, "third_party", "stm32-bare-metal")  # repo 1 overlay: CCM, BKPSRAM, DWT
sys.path.insert(0, os.path.join(ROOT, "tools", "candefs"))
import node_defs as nd  # noqa: E402

pytestmark = pytest.mark.skipif(shutil.which("renode") is None or not os.path.exists(ELF),
                                reason="renode or the stm32f407 build is missing")

HOOK = r'''
can = self.Machine["sysbus.can1"]
def on_sent(frame):
    f = open("{frames}", "a")
    f.write("%03X %s\n" % (frame.Id, "".join("%02X" % b for b in frame.Data)))
    f.close()
can.FrameSent += on_sent
'''


def run_node(seconds, extra=""):
    d = tempfile.mkdtemp(prefix="ri-renode-")
    frames, uart = os.path.join(d, "frames.txt"), os.path.join(d, "uart.bin")
    hook = os.path.join(d, "hook.py")
    with open(hook, "w") as fh:
        fh.write(HOOK.format(frames=frames))
    script = os.path.join(d, "run.resc")
    with open(script, "w") as fh:
        fh.write(f'''mach create "node"
machine LoadPlatformDescription @{R1}/tests/renode/bm-overlay.repl
include @{R1}/tests/renode/models/bm_models.resc
sysbus LoadELF @{ELF}
cpu VectorTableOffset 0x08020200
sysbus.usart2 CreateFileBackend @{uart} true
python "execfile('{hook}')"
{extra}
emulation RunFor "{seconds}"
quit
''')
    out = subprocess.run(["renode", "--disable-xwt", "--console", "-e", f"include @{script}"],
                         capture_output=True, text=True, timeout=600, cwd=R1)
    fr = open(frames).read().splitlines() if os.path.exists(frames) else []
    ub = open(uart, "rb").read() if os.path.exists(uart) else b""
    return fr, ub, out.stdout + out.stderr


@pytest.fixture(scope="module")
def boot():
    return run_node(3)


def test_banner_on_console(boot):
    frames, uart, log = boot
    assert b"rtos-internals node firmware" in uart, log[-2000:]


def test_telemetry_ids_counters_and_crc(boot):
    frames, uart, log = boot
    assert frames, "no CAN frames: " + log[-2000:]
    seen = {}
    for line in frames:
        cid, data = line.split()
        cid, data = int(cid, 16), bytes.fromhex(data)
        u = nd.unpack(cid, data)
        assert u is not None, f"unknown ID 0x{cid:03X}"
        assert u["crc_ok"], f"bad CRC on 0x{cid:03X}"
        assert u["node"] == 1  # no CONFIG record: the default node number
        seen.setdefault(u["name"], []).append(u)
    # 3 s: ACC_SUMMARY every 100 ms, the 1 s frames, TIMING_STATS at start
    assert len(seen.get("ACC_SUMMARY", [])) >= 25
    for name in ("ACC_VIB", "ENV", "NODE_STATUS"):
        assert len(seen.get(name, [])) >= 3, name
    assert "TIMING_STATS" in seen
    counters = [u["counter"] for u in seen["ACC_SUMMARY"]]
    assert all((b - a) & 0xF == 1 for a, b in zip(counters, counters[1:]))  # E2E counter


def test_node_status_running(boot):
    frames, uart, log = boot
    st = [nd.unpack(int(c, 16), bytes.fromhex(d)) for c, d in (l.split() for l in frames)
          if int(c, 16) == 0x201]
    assert st
    assert st[-1]["signals"]["node_state"] == "RUNNING"
