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
sys.path.insert(0, os.path.join(ROOT, "tools", "logdec"))
import logdec  # noqa: E402
import node_defs as nd  # noqa: E402

pytestmark = pytest.mark.skipif(shutil.which("renode") is None or not os.path.exists(ELF),
                                reason="renode or the stm32f407 build is missing")

LAST_UART = b""
# Renode's BME280 model starts at zero pressure, which FW-ENV-05 rejects;
# set bench-like conditions as repo 1's M4 suite does.
ENV_MODEL = "\n".join(["sysbus.i2c1.bme280 Temperature 25", "sysbus.i2c1.bme280 Humidity 60",
                       "sysbus.i2c1.bme280 Pressure 101.325"])  # the model takes kPa
LAST_LOG = ""
HOOK = r'''
can = self.Machine["sysbus.can1"]
def on_sent(frame):
    f = open("{frames}", "a")
    f.write("%03X %s\n" % (frame.Id, "".join("%02X" % b for b in frame.Data)))
    f.close()
can.FrameSent += on_sent
'''


def run_node(seconds, extra="", elf=None, post=""):
    d = tempfile.mkdtemp(prefix="ri-renode-")
    frames, uart = os.path.join(d, "frames.txt"), os.path.join(d, "uart.bin")
    hook = os.path.join(d, "hook.py")
    with open(hook, "w") as fh:
        fh.write(HOOK.format(frames=frames))
    script = os.path.join(d, "run.resc")
    with open(script, "w") as fh:
        fh.write(f'''mach create "node"
include @{R1}/tests/renode/models/bm_types.resc
machine LoadPlatformDescription @{R1}/tests/renode/bm-node.repl
include @{R1}/tests/renode/models/bm_models.resc
sysbus LoadELF @{elf or ELF}
cpu VectorTableOffset 0x08020200
sysbus.usart2 CreateFileBackend @{uart} true
python "execfile('{hook}')"
{extra}
emulation RunFor "{seconds}"
{post}
quit
''')
    out = subprocess.run(["renode", "--disable-xwt", "--console", "-e", f"include @{script}"],
                         capture_output=True, text=True, timeout=600, cwd=R1)
    fr = open(frames).read().splitlines() if os.path.exists(frames) else []
    ub = open(uart, "rb").read() if os.path.exists(uart) else b""
    return fr, ub, out.stdout + out.stderr


@pytest.fixture(scope="module")
def boot():
    return run_node(3, extra=ENV_MODEL)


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


def test_accelerometer_present_with_repo1_model(boot):
    """FW-ACC-01 on repo 1's Renode LIS3DSH model: the accelerometer is found
    (degraded_acc clear) and ACC_SUMMARY carries real values, not the
    not-available code."""
    frames, uart, log = boot
    st = [nd.unpack(int(c, 16), bytes.fromhex(d)) for c, d in (l.split() for l in frames)
          if int(c, 16) == 0x201]
    assert st[-1]["signals"]["degraded_acc"] == 0
    acc = [nd.unpack(int(c, 16), bytes.fromhex(d)) for c, d in (l.split() for l in frames)
           if int(c, 16) == 0x101]
    assert acc[-1]["signals"]["az"] is not None


# ---- T-RENODE-02: UDS over ISO-TP against the node's CAN model ------------
# A reactive tester running in Renode's Python: it starts on the first
# NODE_STATUS, sends each request as a single frame on 0x7E0, answers a first
# frame from 0x7E8 with flow control (BS 0, STmin 0), reassembles the response
# and writes it to a file, then sends the next request.
TESTER = r'''
import System
from Antmicro.Renode.Core.CAN import CANMessageFrame
can = self.Machine["sysbus.can1"]
reqs = [{reqs}]
st = {{"i": -1, "buf": [], "need": 0}}
def send(cid, data):
    d = list(data) + [0xCC] * (8 - len(data))
    can.OnFrameReceived(CANMessageFrame(cid, System.Array[System.Byte](d)))
def next_req():
    st["i"] += 1
    if st["i"] < len(reqs):
        q = reqs[st["i"]]
        if len(q) <= 7:
            send(0x7E0, [len(q)] + q)
        else:
            st["tx"] = q[6:]
            st["sn"] = 1
            send(0x7E0, [0x10 | (len(q) >> 8), len(q) & 255] + q[:6])
def send_cfs(bs):
    n = 0
    while st.get("tx"):
        send(0x7E0, [0x20 | st["sn"]] + st["tx"][:7])
        st["tx"] = st["tx"][7:]
        st["sn"] = (st["sn"] + 1) & 15
        n += 1
        if bs and n >= bs:
            return
def done(resp):
    f = open("{out}", "a")
    f.write("".join("%02X" % b for b in resp) + "\n")
    f.close()
    if len(resp) == 3 and resp[0] == 0x7F and resp[2] == 0x78:
        return
    next_req()
def on_sent(frame):
    d = list(frame.Data)
    if frame.Id == 0x201 and st["i"] < 0:
        next_req()
    if frame.Id != 0x7E8:
        return
    t = d[0] >> 4
    if t == 3:
        send_cfs(d[1])
        return
    if t == 0:
        done(d[1:1 + (d[0] & 15)])
    elif t == 1:
        st["need"] = ((d[0] & 15) << 8) | d[1]
        st["buf"] = d[2:8]
        send(0x7E0, [0x30, 0, 0])
    elif t == 2:
        st["buf"] += d[1:8]
        if len(st["buf"]) >= st["need"]:
            done(st["buf"][:st["need"]])
can.FrameSent += on_sent
'''


def run_tester(requests, seconds=4, elf=None):
    d = tempfile.mkdtemp(prefix="ri-uds-")
    out = os.path.join(d, "responses.txt")
    reqs = ", ".join("[" + ", ".join(str(b) for b in r) + "]" for r in requests)
    tester = os.path.join(d, "tester.py")
    with open(tester, "w") as fh:
        fh.write(TESTER.format(reqs=reqs, out=out))
    global LAST_UART, LAST_LOG
    _, LAST_UART, LAST_LOG = run_node(seconds, extra=f'python "execfile(\'{tester}\')"', elf=elf)
    return [bytes.fromhex(l) for l in open(out).read().split()] if os.path.exists(out) else []


def test_uds_sessions_dids_and_nrcs():
    rs = run_tester([[0x10, 0x03], [0x22, 0xF1, 0x86], [0x3E, 0x00], [0x22, 0xFD, 0x20],
                     [0x22, 0x12, 0x34], [0x31, 0x01, 0xFF, 0x00], [0x22, 0xF1, 0x89, 0xFD, 0x25],
                     [0x10, 0x01]])
    assert len(rs) == 8, rs
    assert rs[0] == bytes([0x50, 0x03, 0x00, 0x32, 0x01, 0xF4])
    assert rs[1] == bytes([0x62, 0xF1, 0x86, 0x03])
    assert rs[2] == bytes([0x7E, 0x00])
    assert rs[3][:3] == bytes([0x62, 0xFD, 0x20]) and rs[3][3] == 1  # multi-frame, layout 1
    assert rs[3][4] == 8 and len(rs[3]) == 5 + 16 * 8                 # eight tasks
    assert rs[4] == bytes([0x7F, 0x22, 0x31])
    assert rs[5] == bytes([0x7F, 0x31, 0x7F])                         # erase only in programming
    assert rs[6][:3] == bytes([0x62, 0xF1, 0x89]) and len(rs[6]) == 3 + 8 + 2 + 24
    assert rs[7][:2] == bytes([0x50, 0x01])


def test_update_refused_without_boot_state():
    """M9e guard on the board image: Renode's flash holds no boot-state
    record (repo 2's bootloader never ran), so lib/bootstate refuses to mark
    slot B empty and the erase routine answers NRC 0x22 instead of touching
    the slot; RequestDownload is then refused too. The signed download and
    trial boot through repo 2's bootloader is T-RENODE-03
    (test_node_update_renode.py)."""
    rs = run_tester([[0x10, 0x02], [0x31, 0x01, 0xFF, 0x00],
                     [0x34, 0x00, 0x44, 0x08, 0x08, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00],
                     [0x22, 0xFD, 0x22]], seconds=3)
    assert rs[0][:2] == bytes([0x50, 0x02])
    assert rs[1] == bytes([0x7F, 0x31, 0x22])
    assert rs[2] == bytes([0x7F, 0x34, 0x22])
    import logdec
    body = LAST_UART.split(bytes([13, 10]), 1)[1]  # after the banner line
    lines, _ = logdec.decode_stream(body, logdec.load_events())
    assert any("BOOTSTATE_ERROR: boot-state call 2" in l for l in lines)


ELF_DBG = os.path.join(ROOT, "build", "stm32f407", "app", "node_slotA_dbg.elf")


@pytest.mark.skipif(not os.path.exists(ELF_DBG), reason="debug image not built")
def test_renode_04_starved_task_breadcrumb_and_iwdg():
    """T-RENODE-04: RID 0xF0F0 op 2 stops env_task (task id 5) checking in.
    The supervisor finds the 300 ms window missed, logs WDG_STARVED with the
    task and its last check-in (the breadcrumb), stops kicking, NODE_STATUS
    goes to FAULT, and the IWDG model resets the machine (the reset cause
    after reboot needs repo 2's bootloader to restart the slot: T-FI-03)."""
    rs = run_tester([[0x10, 0x03], [0x31, 0x01, 0xF0, 0xF0, 0x02, 0x05, 0, 0, 0, 0]],
                    seconds=24, elf=ELF_DBG)
    assert rs[1] == bytes([0x71, 0x01, 0xF0, 0xF0, 0x00]), rs
    lines, _ = logdec.decode_stream(LAST_UART.split(bytes([13, 10]), 1)[1], logdec.load_events())
    starved = [l for l in lines if "WDG_STARVED" in l]
    assert starved and "task 5 starved" in starved[0], lines
    assert "INJECT" in "".join(lines)
    assert "iwdg" in LAST_LOG.lower() or "reset" in LAST_LOG.lower()


def _events_after(requests, seconds):
    run_tester(requests, seconds=seconds, elf=ELF_DBG)
    body = LAST_UART.split(bytes([13, 10]), 1)[1]
    return logdec.decode_stream(body, logdec.load_events())[0]


@pytest.mark.skipif(not os.path.exists(ELF_DBG), reason="debug image not built")
def test_fi_01_overrun_then_miss_then_escalation():
    """T-FI-01 detection logic (M12e): RID 0xF0F0 op 1 inflates acc_task
    (task id 2, T 20 ms, D 10 ms) by 12 ms per job. The overrun monitor in
    the switch-out hook logs OVERRUN before the deadline monitor logs
    DEADLINE_MISS for the same task (TA-REL-04), and three misses in a row
    end in a fault record of class 8, deadline-miss escalation (TA-REL-06).
    Renode's DWT counts instructions, so the cycle numbers are estimates."""
    ev = _events_after([[0x10, 0x03], [0x31, 0x01, 0xF0, 0xF0, 0x01, 0x02, 0, 0, 0x2E, 0xE0]], 4)
    over = next(i for i, l in enumerate(ev) if "OVERRUN: task 2" in l)
    miss = next(i for i, l in enumerate(ev) if "DEADLINE_MISS: task 2" in l)
    assert over <= miss, ev
    assert any("FAULT_RECORD: fault record class 8" in l for l in ev), ev


@pytest.mark.skipif(not os.path.exists(ELF_DBG), reason="debug image not built")
def test_fi_02_interference_miss_in_lower_task():
    """T-FI-02 detection logic (M12e): inflating the supervisor (task id 0,
    top priority, every 250 ms) by 30 ms per job makes the lower acc_task
    (task id 2, D 10 ms) and can_tx (task id 3, D 10 ms) miss through
    interference, with no overrun of their own: the case RTA predicts. Two
    misses per supervisor job stay below the escalation of three in a row,
    so the node keeps running and the logger reports."""
    ev = _events_after([[0x10, 0x03], [0x31, 0x01, 0xF0, 0xF0, 0x01, 0x00, 0, 0, 0x75, 0x30]], 4)
    assert any("DEADLINE_MISS: task 2" in l for l in ev), ev
    assert any("DEADLINE_MISS: task 3" in l for l in ev), ev
    assert not any("OVERRUN: task 2" in l or "OVERRUN: task 3" in l for l in ev), ev
    assert not any("FAULT_RECORD" in l for l in ev), ev


def test_env_with_repo1_bme280_model(boot):
    """FW-ENV-01 to 05 on Renode's BME280 model through repo 1's I2C driver:
    ENV is not degraded and carries plausible values (the model's defaults;
    exact values are set and checked by repo 1's own M4 suite)."""
    frames, uart, log = boot
    env = [nd.unpack(int(c, 16), bytes.fromhex(d)) for c, d in (l.split() for l in frames)
           if int(c, 16) == 0x181]
    assert env and not env[-1]["status_bits"]["env_degraded"]
    sig = env[-1]["signals"]
    assert sig["temperature"] is not None and abs(sig["temperature"] - 25.0) < 1.0
    assert sig["humidity"] is not None and abs(sig["humidity"] - 60.0) < 3.0
    # Pressure: only plausibility. Renode's BME280 model does not invert the
    # datasheet compensation consistently (101.325 kPa reads about 51.6 kPa,
    # 1013.25 reads about 1012 kPa); the compensation itself matches Bosch's
    # worked example (T-HOST-16). docs/emulator-vs-hardware.md E9.
    assert sig["pressure"] is not None and 30000 <= sig["pressure"] <= 110000


DUMP = r'''
data = self.Machine.SystemBus.ReadBytes(0x40024000, 0x1000)
f = open("{out}", "wb")
f.write(bytearray([b & 0xFF for b in data]))
f.close()
'''


def _crash_context(op):
    """Run RID 0xF0F0 with the given op in uds_server, then return backup
    SRAM and the offset of the hook's context (the task name)."""
    d = tempfile.mkdtemp(prefix="ri-fault-")
    dump = os.path.join(d, "bkpsram.bin")
    script = os.path.join(d, "dump.py")
    with open(script, "w") as fh:
        fh.write(DUMP.format(out=dump))
    out = os.path.join(d, "responses.txt")
    tester = os.path.join(d, "tester.py")
    with open(tester, "w") as fh:
        fh.write(TESTER.format(reqs="[0x10, 0x03], [0x31, 0x01, 0xF0, 0xF0, %d, 0x04, 0, 0, 0, 0]" % op,
                               out=out))
    run_node(3, extra="python \"execfile('%s')\"" % tester, elf=ELF_DBG,
             post="python \"execfile('%s')\"" % script)
    mem = open(dump, "rb").read()
    return mem, mem.find(b"uds_server")


CTX_OFF = 136  # offsetof(bm_crash_record_v1, context)


@pytest.mark.skipif(not os.path.exists(ELF_DBG), reason="debug image not built")
def test_renode_05_fault_record_with_rtos_context():
    """T-RENODE-05 / FW-FLT-01, FW-FLT-02: RID 0xF0F0 op 4 executes UDF in
    uds_server. Repo 1's UsageFault path commits its crash record to backup
    SRAM and calls the node's registered fault hook, which writes the task
    name, trace ID, task index and VECTACTIVE into the record's 16-byte
    context. The test reads backup SRAM after the run (end-to-end check of
    repo 1's hook)."""
    mem, i = _crash_context(4)
    assert i >= 0, "no RTOS context in backup SRAM"
    ctx = mem[i:i + 16]
    assert ctx[13] == 4            # task index of uds_server
    assert ctx[14] == 3            # VECTACTIVE: HardFault (UsageFault escalated) or 6
    assert ctx[15] == ord("R")
    assert 0x100 <= i < 0x500       # inside repo 1's crash record area


@pytest.mark.skipif(not os.path.exists(ELF_DBG), reason="debug image not built")
def test_renode_05_assert_record_with_rtos_context():
    """T-RENODE-05, assert path (repo 1): RID 0xF0F0 op 5 fails a
    BM_ASSERT in uds_server. The hook runs in thread mode on the task's own
    stack with frame NULL; the record's reason is ASSERT, its assert fields
    locate the line, and the context names the task with VECTACTIVE 0."""
    mem, i = _crash_context(5)
    assert i >= 0, "no RTOS context in backup SRAM"
    ctx = mem[i:i + 16]
    assert ctx[13] == 4 and ctx[14] == 0 and ctx[15] == ord("R")
    rec = mem[i - CTX_OFF:]
    assert int.from_bytes(rec[24:26], "little") == 7          # BM_CRASH_ASSERT
    assert int.from_bytes(rec[132:136], "little") > 0          # assert_line
    assert int.from_bytes(rec[124:128], "little") >> 24 == 0x08  # assert_pc in flash


def test_isotp_rx_waits_for_the_can_hook_instead_of_polling():
    """FW-ISOTP-06 with repo 1's CAN RX hook (v0.9.4): isotp_rx blocks on a
    task notification given by the RX interrupt, not on a 2 ms poll of the
    ring. A CPU hook on hal_can_drain (one call per isotp_rx loop) counts the
    loops over 4 s with no frame on the bus: polling made about 2000, the
    notification path one per 500 ms idle timeout. UDS through the hook is
    covered by T-RENODE-02 and T-RENODE-03."""
    nm = subprocess.run(["arm-none-eabi-nm", ELF], capture_output=True, text=True).stdout
    addr = next(int(l.split()[0], 16) for l in nm.splitlines() if l.endswith(" hal_can_drain"))
    d = tempfile.mkdtemp(prefix="ri-hook-")
    out = os.path.join(d, "count.txt")
    hook = "import sys; sys.ri_drain = getattr(sys, 'ri_drain', 0) + 1"
    post = os.path.join(d, "post.py")
    with open(post, "w") as fh:
        fh.write("import sys\nf = open('%s', 'w')\nf.write(str(getattr(sys, 'ri_drain', 0)))\nf.close()\n" % out)
    run_node(4, extra='cpu AddHook 0x%08X "%s"' % (addr, hook), post="python \"execfile('%s')\"" % post)
    n = int(open(out).read())
    assert 1 <= n <= 40, n


def test_accelerometer_at_400_hz_from_the_fifo():
    """FW-ACC-02, FW-ACC-03 on repo 1 v0.9.5: the LIS3DSH runs at 400 Hz with
    an 8-sample FIFO watermark on INT1, one SPI DMA burst per watermark. A CPU
    hook on the node's watermark callback counts the bursts over 4 s of
    virtual time: about 50 a second (the polled 100 Hz path makes none). The
    telemetry carries real values, and the log has no ACC_STALL or
    ACC_OVERRUN after boot."""
    nm = subprocess.run(["arm-none-eabi-nm", ELF], capture_output=True, text=True).stdout
    addrs = [int(l.split()[0], 16) for l in nm.splitlines() if l.endswith(" acc_fifo_isr")]
    assert addrs, "no acc_fifo_isr in the image"
    d = tempfile.mkdtemp(prefix="ri-fifo-")
    out = os.path.join(d, "count.txt")
    hook = "import sys; sys.ri_fifo = getattr(sys, 'ri_fifo', 0) + 1"
    post = os.path.join(d, "post.py")
    with open(post, "w") as fh:
        fh.write("import sys\nf = open('%s', 'w')\nf.write(str(getattr(sys, 'ri_fifo', 0)))\nf.close()\n" % out)
    frames, uart, log = run_node(4, extra=ENV_MODEL + "\n" + 'cpu AddHook 0x%08X "%s"' % (min(addrs), hook),
                                 post="python \"execfile('%s')\"" % post)
    n = int(open(out).read())
    assert 150 <= n <= 220, n  # 4 s at 50 a second, less the boot
    acc = [nd.unpack(int(c, 16), bytes.fromhex(x)) for c, x in (l.split() for l in frames)
           if int(c, 16) == 0x101]
    assert acc and acc[-1]["signals"]["az"] is not None
    lines, _ = logdec.decode_stream(uart.split(bytes([13, 10]), 1)[1], logdec.load_events())
    assert not [l for l in lines if "ACC_STALL" in l or "ACC_OVERRUN" in l], lines


def test_bootloader_dids_mirrored_with_repo2_layouts():
    """Shared contract 00-index.md, resolved conflict 1: the application
    answers the bootloader's 0xFD00 to 0xFD02 and 0xFD10 with repo 2's
    layouts. Regression for M13e, where 22 FD10 got NRC 0x31 and the
    gateway's update stopped. Without a bootloader there is no boot share,
    so 0xFD01 is zeros; 0xFD02 still answers with the empty store's values,
    as repo 2's does."""
    rs = run_tester([[0x22, 0xFD, 0x10], [0x22, 0xFD, 0x01], [0x22, 0xFD, 0x02]], seconds=3)
    assert rs[0] == bytes([0x62, 0xFD, 0x10, 0x00]), rs
    assert rs[1][:3] == bytes([0x62, 0xFD, 0x01]) and len(rs[1]) == 3 + 200
    assert rs[1][3:] == bytes(200)
    assert rs[2][:3] == bytes([0x62, 0xFD, 0x02]) and len(rs[2]) == 3 + 32
    assert rs[2][3 + 20:3 + 24] == bytes(4)  # COBS discards: none in the application
