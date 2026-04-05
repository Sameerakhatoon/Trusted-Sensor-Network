"""T-RENODE-03: signed download, trial boot and confirm through repo 2's
bootloader (option A of repo 2's docs/renode-bringup.md).

Repo 2's dev bootloader (built from the pinned submodule into
build/repo2-fw-dev by tools/ci/repo2_boot.sh) sits in front of the signed
slot A image. The first boot provisions the store and jumps to slot A. A
tester in Renode's Python then runs the update over UDS on ISO-TP:
programming session, erase of slot B (with response-pending), RequestDownload,
TransferData in 2048-byte blocks of the signed slot B image, RequestTransferExit,
RID 0xFF01 (repo 2's parser and Ed25519 check, then bs_mark_pending), and
ECUReset. The bootloader verifies slot B and boots it as a trial; the node's
health task sees three good watchdog windows and a gateway heartbeat (sent by
the tester) and calls bs_confirm_current; the next reset commits slot B.

The tester sends consecutive frames one per millisecond of virtual time
(machine.ScheduleAction), honouring the node's flow control (BS 8, STmin 1).

Run: python3 -m pytest tests/renode/test_node_update_renode.py
@verifies FW-UPD-08 FW-UPD-09 FW-UPD-10 FW-HLT-01 FW-HLT-03
"""
import os
import shutil
import subprocess
import sys
import tempfile

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
APP = os.path.join(ROOT, "build", "stm32f407", "app")
BL = os.path.join(ROOT, "build", "repo2-fw-dev", "firmware")
R1 = os.path.join(ROOT, "third_party", "stm32-bare-metal")
R2 = os.path.join(ROOT, "third_party", "secure-bootloader")
IMG_A, IMG_B = os.path.join(APP, "node_slotA.tsn"), os.path.join(APP, "node_slotB.tsn")
BOOT, GOLDEN = os.path.join(BL, "bootloader.elf"), os.path.join(BL, "golden.tsn")
sys.path.insert(0, os.path.join(ROOT, "tools", "candefs"))
sys.path.insert(0, os.path.join(ROOT, "tools", "logdec"))
import logdec  # noqa: E402
import node_defs as nd  # noqa: E402

pytestmark = pytest.mark.skipif(
    shutil.which("renode") is None or not all(map(os.path.exists, (IMG_A, IMG_B, BOOT, GOLDEN))),
    reason="renode, the signed node images or repo 2's bootloader build is missing")

SLOT_B = 0x08080000
ENV_MODEL = "\n".join(["sysbus.i2c1.bme280 Temperature 25", "sysbus.i2c1.bme280 Humidity 60",
                       "sysbus.i2c1.bme280 Pressure 101.325"])

# Steps: ("req", [bytes]) sends one request and waits for its final response;
# ("dl", path) sends the file as TransferData blocks; ("wait", mask, value, n)
# waits for n NODE_STATUS frames with (byte 1 & mask) == value.
TESTER = r'''
import System
from Antmicro.Renode.Core.CAN import CANMessageFrame
from Antmicro.Renode.Time import TimeInterval
m = self.Machine
can = m["sysbus.can1"]
steps = {steps}
hb = {heartbeats}
st = {{"i": -1, "buf": [], "need": 0, "tx": [], "sn": 1, "hb": 0, "seen": 0, "bsc": 0, "busy": False}}
def log(s):
    f = open("{out}", "a")
    f.write(s + "\n")
    f.close()
def send(cid, data):
    d = list(data) + [0xCC] * (8 - len(data))
    can.OnFrameReceived(CANMessageFrame(cid, System.Array[System.Byte](d)))
def request(q):
    st["busy"] = True
    if len(q) <= 7:
        send(0x7E0, [len(q)] + q)
    else:
        st["tx"] = q[6:]
        st["sn"] = 1
        send(0x7E0, [0x10 | (len(q) >> 8), len(q) & 255] + q[:6])
def cf_burst(bs):
    st["left"] = bs if bs else 4096
    cf_one(None)
def cf_one(_):
    if not st["tx"] or st["left"] <= 0:
        return
    send(0x7E0, [0x20 | st["sn"]] + st["tx"][:7])
    st["tx"] = st["tx"][7:]
    st["sn"] = (st["sn"] + 1) & 15
    st["left"] -= 1
    if st["tx"] and st["left"] > 0:
        m.ScheduleAction(TimeInterval.FromMilliseconds(1), System.Action[TimeInterval](cf_one))
def run_step():
    while True:
        st["i"] += 1
        if st["i"] >= len(steps):
            log("DONE")
            return
        s = steps[st["i"]]
        if s[0] == "req":
            log("STEP %d req" % st["i"])
            request(s[1])
            return
        if s[0] == "dl":
            st["img"] = list(bytearray(open(s[1], "rb").read()))
            st["bsc"] = 0
            st["gap"] = s[2] if len(s) > 2 else 0
            st["reset_after"] = s[3] if len(s) > 3 else 0
            st["blocks_ok"] = 0
            log("STEP %d dl %d" % (st["i"], len(st["img"])))
            next_block()
            return
        if s[0] == "wait":
            st["seen"] = 0
            log("STEP %d wait" % st["i"])
            return
def next_block():
    if not st["img"]:
        st["img"] = None
        log("BLOCKS %d" % st.get("blocks_ok", 0))
        run_step()
        return
    st["bsc"] = (st["bsc"] + 1) & 255
    blk = st["img"][:2048]
    st["img"] = st["img"][2048:]
    request([0x36, st["bsc"]] + blk)
def done(resp):
    st["busy"] = False
    h = "".join("%02X" % b for b in resp)
    if len(resp) == 3 and resp[0] == 0x7F and resp[2] == 0x78:
        st["busy"] = True
        return
    if resp[0] == 0x76:
        if st.get("img") is not None:
            st["blocks_ok"] += 1
            if st.get("reset_after") and st["blocks_ok"] == st["reset_after"]:
                # a machine reset part-way through the download, as the vcan
                # launcher's "reset N" makes (flash kept); the next step runs
                log("RESET after %d blocks" % st["blocks_ok"])
                st["img"] = None
                m.RequestReset()
                run_step()
                return
            if st.get("gap"):  # the tester waits this long (virtual time) before the next block
                m.ScheduleAction(TimeInterval.FromMilliseconds(st["gap"]),
                                 System.Action[TimeInterval](lambda t: next_block()))
            else:
                next_block()
            return
    log("RSP " + h)
    run_step()
def on_sent(frame):
    d = list(frame.Data)
    if frame.Id == 0x201:
        log("ST %02X%02X" % (d[0], d[1]))
        send(0x010, hb[st["hb"] % len(hb)])
        st["hb"] += 1
        if st["i"] < 0:
            run_step()
        elif st["i"] < len(steps) and steps[st["i"]][0] == "wait" and not st["busy"]:
            s = steps[st["i"]]
            if (d[1] & s[1]) == s[2]:
                st["seen"] += 1
                if st["seen"] >= s[3]:
                    run_step()
        return
    if frame.Id != 0x7E8:
        return
    t = d[0] >> 4
    if t == 3:
        cf_burst(d[1])
    elif t == 0:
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


def _py(steps):
    out = []
    for s in steps:
        if s[0] == "req":
            out.append('("req", [%s])' % ", ".join(str(b) for b in s[1]))
        elif s[0] == "dl":
            out.append('("dl", "%s", %d, %d)' % (s[1], s[2] if len(s) > 2 else 0, s[3] if len(s) > 3 else 0))
        else:
            out.append('("wait", %d, %d, %d)' % s[1:])
    return "[" + ", ".join(out) + "]"


def update_steps():
    size = os.path.getsize(IMG_B)
    return [
        ("req", [0x22, 0xFD, 0x00]),
        ("req", [0x10, 0x02]),
        ("req", [0x31, 0x01, 0xFF, 0x00]),
        ("req", [0x34, 0x00, 0x44] + list(SLOT_B.to_bytes(4, "big")) + list(size.to_bytes(4, "big"))),
        ("dl", IMG_B),
        ("req", [0x37]),
        ("req", [0x31, 0x01, 0xFF, 0x01]),
        ("req", [0x11, 0x01]),
        ("wait", 0x03, 0x03, 1),   # slot B, trial boot
        ("req", [0x22, 0xFD, 0x00]),
        ("wait", 0x05, 0x05, 1),   # slot B, confirmed
        ("req", [0x22, 0xFD, 0x00]),  # confirm requested, not yet committed
        ("req", [0x11, 0x01]),
        ("wait", 0x07, 0x05, 2),   # slot B, confirmed, no trial: committed
        ("req", [0x22, 0xFD, 0x00]),
        ("req", [0x22, 0xFD, 0x10]),  # the bootloader DIDs, mirrored
        ("req", [0x22, 0xFD, 0x01]),
        ("req", [0x22, 0xFD, 0x02]),
    ]


def run_update(seconds, steps=None, post=""):
    d = tempfile.mkdtemp(prefix="ri-t03-")
    out, uart = os.path.join(d, "tester.txt"), os.path.join(d, "uart.bin")
    steps = steps or update_steps()
    hbs = [list(nd.pack("GW_HEARTBEAT", counter=i, gw_time_s=1000 + i, gw_state=0)[1])
           for i in range(16)]
    tester = os.path.join(d, "tester.py")
    with open(tester, "w") as fh:
        fh.write(TESTER.format(steps=_py(steps), heartbeats=repr(hbs), out=out))
    script = os.path.join(d, "run.resc")
    with open(script, "w") as fh:
        fh.write(f'''mach create "node"
include @{R1}/tests/renode/models/bm_types.resc
machine LoadPlatformDescription @{R1}/tests/renode/bm-node.repl
sysbus Unregister sysbus.rom1
sysbus Unregister sysbus.adc1
machine LoadPlatformDescriptionFromString "sysmem: Python.PythonPeripheral @ sysbus 0x1FFF7800 {{ size: 0x240; initable: true; filename: \\"{R2}/tools/renode/sysmem.py\\" }}"
machine LoadPlatformDescriptionFromString "adc1: Python.PythonPeripheral @ sysbus 0x40012000 {{ size: 0x400; initable: true; filename: \\"{R2}/tools/renode/adc_stub.py\\" }}"
include @{R1}/tests/renode/models/bm_models.resc
include @{R2}/tools/renode/reset_macro.resc
# Renode 1.17 erases only part of sectors 4 and 5 (repo 2's flash_erase_fix.py)
sysbus.flash_controller AddBeforeWriteDoubleWordHook 0x10 "import sys; sys.path.insert(0, '{R2}/tools/renode'); import flash_erase_fix; value = flash_erase_fix.cr_write(value)"
sysbus LoadELF @{BOOT}
cpu VectorTableOffset 0x08000000
sysbus LoadBinary @{IMG_A} 0x08020000
sysbus LoadBinary @{GOLDEN} 0x080E0000
sysbus.usart2 CreateFileBackend @{uart} true
{ENV_MODEL}
python "execfile('{tester}')"
emulation RunFor "{seconds}"
{post}
quit
''')
    # Renode quits on stdin EOF: keep a pipe open until it is done.
    p = subprocess.Popen(["renode", "--disable-xwt", "--console", "-e", f"include @{script}"],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, cwd=R1)
    log, _ = p.communicate(timeout=1500)
    lines = open(out).read().splitlines() if os.path.exists(out) else []
    ub = open(uart, "rb").read() if os.path.exists(uart) else b""
    return lines, ub, log


@pytest.fixture(scope="module")
def update():
    return run_update(40)


def _responses(lines):
    return [bytes.fromhex(l[4:]) for l in lines if l.startswith("RSP ")]


def test_first_boot_provisions_and_runs_slot_a(update):
    lines, uart, log = update
    rs = _responses(lines)
    assert rs, log[-3000:]
    fd00 = rs[0]
    assert fd00[:3] == bytes([0x62, 0xFD, 0x00]), fd00
    body = fd00[3:]
    assert body[1] == 0 and body[2] == 0        # store and node: slot A
    assert body[3] == 0xA5                      # slot A CONFIRMED (PROVISION record)


def test_download_check_and_reset_to_trial(update):
    lines, uart, log = update
    rs = _responses(lines)
    assert len(rs) >= 7, (rs, lines[-20:])
    assert rs[1][:2] == bytes([0x50, 0x02])
    assert rs[2][:4] == bytes([0x71, 0x01, 0xFF, 0x00])
    assert rs[3][:2] == bytes([0x74, 0x20])
    assert rs[4] == bytes([0x77])
    assert rs[5][:4] == bytes([0x71, 0x01, 0xFF, 0x01]) and rs[5][4:5] in (b"", b"\x00"), rs[5]
    assert rs[6][:2] == bytes([0x51, 0x01])
    trial = rs[7][3:]
    assert trial[1] == 0 and trial[2] == 1      # store still names A; the node runs B
    assert trial[4] == 0x3C                     # slot B in TRIAL
    assert trial[27] & 0x20                     # trial flag


def test_health_confirms_and_next_boot_commits(update):
    lines, uart, log = update
    assert "DONE" in lines, lines[-30:]
    st = [int(l[3:], 16) for l in lines if l.startswith("ST ")]
    assert any((s & 0x07) == 0x03 for s in st)   # trial, not yet confirmed
    assert (st[-1] & 0x07) == 0x05               # committed slot B
    final = _responses(lines)[-4][3:]
    assert final[1] == 1 and final[4] == 0xA5    # slot B CONFIRMED
    assert final[27] & 0x20 == 0                 # no trial
    assert final[20:24] == (2).to_bytes(4, "big")  # security floor raised to B's counter
    boots = _boots(uart)
    assert any("IMAGE_CONFIRMED" in e for e in boots[1]), boots[1][-20:]


def _boots(uart):
    """The decoded event log of each boot, split at the console banner."""
    out = []
    for part in uart.split(b"rtos-internals node firmware")[1:]:
        out.append(logdec.decode_stream(part.split(bytes([13, 10]), 1)[-1], logdec.load_events())[0])
    return out


def _status(lines):
    return [int(l[3:], 16) & 0xFF for l in lines if l.startswith("ST ")]


def test_check_result_logged_before_the_reset(update):
    """Regression: the commanded reset 20 ms after ECUReset lost every event of
    the last second (the logger drains once a second; .noinit does not survive
    the bootloader in between), the check result among them. The ring is now
    flushed before a commanded reset."""
    lines, uart, log = update
    boots = _boots(uart)
    assert len(boots) >= 3, len(boots)
    assert any("CHECK_RESULT" in e and "status 0," in e for e in boots[0]), boots[0][-15:]


def test_no_uds_server_overrun_during_download(update):
    """Regression: every TransferData job overran uds_server's 500 us budget;
    it now runs under the task's download budget (download_c_us)."""
    lines, uart, log = update
    first = _boots(uart)[0]
    assert any("DOWNLOAD_END" in e for e in first), first[-15:]
    assert not [e for e in first if "OVERRUN" in e and "task 4 overran" in e], first[-15:]


def test_reset_cause_from_the_boot_share(update):
    """Regression: under repo 2's bootloader RCC_CSR is already cleared and
    NODE_STATUS said reset cause 31 (unknown); the node now reads the cause
    the bootloader recorded in the boot share. The trial boot follows an
    ECUReset, so its cause is SOFTWARE."""
    lines, uart, log = update
    causes = [(b >> 3) & 0x1F for b in _status(lines)]
    assert 31 not in causes, causes
    trial = [(b >> 3) & 0x1F for b in _status(lines) if (b & 0x03) == 0x03]
    assert trial and trial[0] == 4, trial


def test_bootloader_dids_mirrored_behind_the_bootloader(update):
    """The application's 0xFD10, 0xFD01 and 0xFD02 behind repo 2's real
    bootloader (shared contract 00-index.md, resolved conflict 1): mode 0x00,
    the boot share's first 200 bytes (magic "BSHR", slot B, the decoded
    software reset), and the store counters with the record sequence of the
    final 0xFD00."""
    lines, uart, log = update
    rs = _responses(lines)
    fd00, fd10, fd01, fd02 = rs[-4], rs[-3], rs[-2], rs[-1]
    assert fd10 == bytes([0x62, 0xFD, 0x10, 0x00]), fd10
    share = fd01[3:]
    assert fd01[:3] == bytes([0x62, 0xFD, 0x01]) and len(share) == 200
    assert share[:4] == (0x52485342).to_bytes(4, "little")      # "BSHR"
    assert share[13] == 1                                        # boot_slot: B
    assert share[15] == 6                                        # reset_cause: software
    assert fd02[:3] == bytes([0x62, 0xFD, 0x02]) and len(fd02) == 3 + 32
    assert fd02[3:7] == fd00[3 + 28:3 + 32]                      # record sequence
    assert fd02[3 + 20:3 + 24] == bytes(4)                       # COBS discards: none


SLOT_A = 0x08020000


def test_second_update_into_slot_a():
    """After slot B is committed, a second signed update goes into slot A,
    whose first sector is sector 5: the case Renode 1.17's flash controller
    erases only partly (repo 2's flash_erase_fix.py, installed in this setup
    and in the vcan launcher). Slot A 0.3.0+3 (counter 3) is downloaded,
    checked, trial-booted, confirmed and committed; the floor rises to 3."""
    d = tempfile.mkdtemp(prefix="ri-imgs-")
    subprocess.run(["bash", os.path.join(ROOT, "tools", "sim", "make-update-images.sh"), "--out", d],
                   check=True, capture_output=True)
    img_a = os.path.join(d, "node_slotA_v3.tsn")
    size = os.path.getsize(img_a)
    steps = update_steps() + [
        ("req", [0x10, 0x02]),
        ("req", [0x31, 0x01, 0xFF, 0x00]),
        ("req", [0x34, 0x00, 0x44] + list(SLOT_A.to_bytes(4, "big")) + list(size.to_bytes(4, "big"))),
        ("dl", img_a),
        ("req", [0x37]),
        ("req", [0x31, 0x01, 0xFF, 0x01]),
        ("req", [0x11, 0x01]),
        ("wait", 0x03, 0x02, 1),   # slot A, trial boot
        ("wait", 0x05, 0x04, 1),   # slot A, confirmed
        ("req", [0x11, 0x01]),
        ("wait", 0x07, 0x04, 2),   # slot A, confirmed, no trial: committed
        ("req", [0x22, 0xFD, 0x00]),
    ]
    lines, uart, log = run_update(90, steps)
    assert "DONE" in lines, lines[-30:]
    rs = _responses(lines)
    check = [r for r in rs if r[:4] == bytes([0x71, 0x01, 0xFF, 0x01])]
    assert len(check) == 2 and all(c[4:5] == b"\x00" for c in check), check
    final = rs[-1][3:]
    assert final[1] == 0 and final[3] == 0xA5        # slot A active and CONFIRMED
    assert final[20:24] == (3).to_bytes(4, "big")    # floor raised to slot A's counter


BKP1R = 0x40002854  # RTC_BKP1R: repo 2's failed-boot counter (SB-REC-06)


def test_seven_boots_stay_in_the_application():
    """SB-REC-06 boot OK mark (M13e round 9): repo 2's bootloader counts every
    jump into the application in RTC_BKP1R and enters recovery at 5 whatever
    the slots say, so the application clears it once healthy. Seven
    ECUResets in a row: every boot comes back RUNNING in the application
    (22 FD10 = 00 after the last), and the counter reads 0 at the end."""
    steps = [("wait", 0, 0, 1)]
    for _ in range(7):
        steps += [("wait", 0, 0, 4),           # healthy for a few windows
                  ("req", [0x11, 0x01]),
                  ("wait", 0x07, 0x04, 1)]     # back: slot A, confirmed, no trial
    steps += [("wait", 0, 0, 4), ("req", [0x22, 0xFD, 0x10])]
    d = tempfile.mkdtemp(prefix="ri-boots-")
    out = os.path.join(d, "bkp1r.txt")
    post_py = os.path.join(d, "post.py")
    with open(post_py, "w") as fh:  # the RTC's backup register 1 (offset 0x54)
        fh.write("v = self.Machine['sysbus.rtc'].ReadDoubleWord(0x54)\n"
                 "f = open('%s', 'w')\nf.write(str(v))\nf.close()\n" % out)
    lines, uart, log = run_update(80, steps, post="python \"execfile('%s')\"" % post_py)
    assert "DONE" in lines, lines[-20:]
    rs = _responses(lines)
    assert sum(r[:2] == bytes([0x51, 0x01]) for r in rs) == 7
    assert rs[-1] == bytes([0x62, 0xFD, 0x10, 0x00]), rs[-1]   # still the application
    banners = uart.count(b"rtos-internals node firmware")
    assert banners == 8, banners                              # 1 + 7 boots, no recovery
    assert b"TSNBL" not in uart                               # the bootloader never stayed
    assert int(open(out).read()) == 0


def test_every_contract_did_answers_behind_the_bootloader():
    """Every DID of the UDS contract (docs/can/uds-application.md, node_defs
    UDS["dids"]) answers positively behind repo 2's bootloader, including
    0xFD23 with no crash recorded (02 00 00 00); M13e round 9 found 0xFD23
    answering NRC 0x31."""
    dids = [d["did"] for d in nd.UDS["dids"]]
    steps = [("wait", 0, 0, 2)] + [("req", [0x22, d >> 8, d & 0xFF]) for d in dids]
    lines, uart, log = run_update(20, steps)
    rs = _responses(lines)
    assert len(rs) == len(dids), (len(rs), lines[-10:])
    for did, r in zip(dids, rs):
        assert r[:3] == bytes([0x62, did >> 8, did & 0xFF]), (hex(did), r[:4])
    fd23 = rs[dids.index(0xFD23)]
    assert fd23[3:] == bytes([2, 0, 0, 0]), fd23  # layout 2, no record


def test_session_holds_across_4_s_gaps_between_blocks():
    """ISO 14229-2 S3 (5 s) restarted by every request (FW-UDS-03): with 4 s
    of virtual time between TransferData blocks the programming session
    holds for the whole download, RequestTransferExit and the check (which
    answers 0x78 first) succeed. M13e saw the session drop mid-download when
    the emulated node's idle time ran ahead of the gateway's host time; the
    launcher now keeps virtual time from advancing faster than host time
    while the node idles."""
    size = os.path.getsize(IMG_B)
    steps = [("wait", 0, 0, 1),
             ("req", [0x10, 0x02]),
             ("req", [0x31, 0x01, 0xFF, 0x00]),
             ("req", [0x34, 0x00, 0x44] + list(SLOT_B.to_bytes(4, "big")) + list(size.to_bytes(4, "big"))),
             ("dl", IMG_B, 4000),
             ("req", [0x37]),
             ("req", [0x31, 0x01, 0xFF, 0x01])]
    lines, uart, log = run_update(200, steps)
    assert "DONE" in lines, lines[-20:]
    blocks = [int(l.split()[1]) for l in lines if l.startswith("BLOCKS ")]
    assert blocks == [(size + 2047) // 2048], blocks
    rs = _responses(lines)
    assert rs[-2] == bytes([0x77]), rs[-2]
    assert rs[-1] == bytes([0x71, 0x01, 0xFF, 0x01, 0x00]), rs[-1]
    assert not [r for r in rs if r[0] == 0x7F], rs


def test_confirm_request_bit_until_the_commit(update):
    """Repo 2 v0.2.1: 0xFD00 byte 27 bit 6 is set while the running trial
    slot has its confirm request pending; the slot still reads TRIAL until
    the next boot commits it, and the bit is gone after that boot."""
    lines, uart, log = update
    rs = _responses(lines)
    pending = rs[8][3:]
    assert rs[8][:3] == bytes([0x62, 0xFD, 0x00]), rs[8]
    assert pending[4] == 0x3C and pending[27] & 0x40, pending.hex()  # B TRIAL, confirm requested
    final = rs[-4][3:]
    assert final[4] == 0xA5 and not final[27] & 0x60, final.hex()   # committed, bits clear


def test_download_after_a_reset_mid_download():
    """M13e round 16, scenario 05: slot B committed, a download into slot A is
    cut by a machine reset after 3 blocks (flash kept, as the launcher's
    "reset N"); after the reboot the node runs B, and a fresh download into
    slot A completes and passes the check."""
    d = tempfile.mkdtemp(prefix="ri-imgs-")
    subprocess.run(["bash", os.path.join(ROOT, "tools", "sim", "make-update-images.sh"), "--out", d],
                   check=True, capture_output=True)
    img_a = os.path.join(d, "node_slotA_v3.tsn")
    size = os.path.getsize(img_a)
    to_a = [("req", [0x10, 0x02]),
            ("req", [0x31, 0x01, 0xFF, 0x00]),
            ("req", [0x34, 0x00, 0x44] + list(SLOT_A.to_bytes(4, "big")) + list(size.to_bytes(4, "big")))]
    steps = update_steps() + to_a + [("dl", img_a, 0, 3),
                                    ("wait", 0x07, 0x05, 2)] + to_a + [  # back on B, committed
        ("dl", img_a),
        ("req", [0x37]),
        ("req", [0x31, 0x01, 0xFF, 0x01]),
    ]
    lines, uart, log = run_update(120, steps)
    assert "DONE" in lines, lines[-30:]
    assert any(l.startswith("RESET after 3") for l in lines)
    rs = _responses(lines)
    assert rs[-2] == bytes([0x77]), rs[-6:]
    assert rs[-1] == bytes([0x71, 0x01, 0xFF, 0x01, 0x00]), rs[-1]


def test_m11_tickless_sleep_and_stop_with_rtc_wake():
    """M11 Me (spec 8a, "enters WFI or Stop and wakes on the RTC"): the node's
    low-power idle observed in Renode. Two facts.

    - The FreeRTOS tickless idle hook puts the core to WFI during normal idle;
      the power statistics (DID 0xFD24, index 1) show the Sleep entry count
      growing (the field counts Sleep entries today, not milliseconds).
      The deep tickless PWR_STOP branch is not entered in the full task set,
      because can_tx sends telemetry every 10 ms and keeps every idle gap below
      TASKSET_STOP_THRESHOLD_MS (30 ms), so 0xFD24 Stop entries stay 0.
    - Deep Stop with a wake from the RTC wakeup timer is reached through quiet
      mode (RID 0xFF02): the node pauses sampling, enters Stop, the RTC keeps
      wall time, and the RTC wakeup timer wakes it at the timeout. The node is
      silent while it sleeps (no NODE_STATUS) and resumes afterwards; the
      QUIET_WAKE event records the time slept, measured on the RTC, and the
      timeout (reason 3) as the wake. A CAN frame does not wake the node here:
      the first frame is dropped by design, and Renode does not route a CAN
      edge to EXTI 0 (difference E11), so only the RTC wakeup timer wakes it.

    On the board T-PWR-01 to T-PWR-05 measure the current in each mode and the
    wake latency; this test asserts the mode transitions, not the current.
    @verifies FW-PWR-01 FW-PWR-03 FW-PWR-04 FW-PWR-05
    """
    import struct
    quiet_s = 2
    steps = [
        ("wait", 0x00, 0x00, 4),                           # boot and run a few seconds
        ("req", [0x22, 0xFD, 0x24]),                       # power statistics, before
        ("req", [0x10, 0x03]),                             # extended session
        ("req", [0x31, 0x01, 0xFF, 0x02, 0x00, quiet_s]),  # quiet mode, 2 s timeout
        ("wait", 0x00, 0x00, 3),                           # resumes only after the RTC wakes it
        ("req", [0x31, 0x03, 0xFF, 0x02]),                 # quiet result: state, wake, seconds
        ("req", [0x22, 0xFD, 0x24]),                       # power statistics, after
    ]
    lines, uart, log = run_update(25, steps)
    assert "DONE" in lines, lines[-30:]
    rs = _responses(lines)

    pw = [r for r in rs if r[:3] == bytes([0x62, 0xFD, 0x24])]
    assert len(pw) == 2, rs
    before = struct.unpack("<8I", pw[0][3:3 + 32])
    after = struct.unpack("<8I", pw[1][3:3 + 32])
    # the tickless idle hook ran WFI during idle: uptime (index 0) and the
    # Sleep entry count (index 1) are nonzero and the count does not regress
    assert after[0] > 0 and after[1] > 0 and after[1] >= before[1], (before, after)
    # the deep tickless PWR_STOP branch is not reached (10 ms telemetry caps idle)
    assert before[3] == 0 and after[3] == 0, (before, after)

    # quiet result: AWAKE (0), woken by the timeout / RTC (3), about quiet_s seconds
    qr = [r for r in rs if r[:4] == bytes([0x71, 0x03, 0xFF, 0x02])]
    assert qr, rs
    r = qr[-1]
    assert r[4] == 0x00 and r[5] == 3, r
    assert (r[6] << 8 | r[7]) == quiet_s, r

    # the node entered Stop and the RTC wakeup timer woke it at the timeout
    dec, _ = logdec.decode_stream(uart, logdec.load_events())
    wakes = [l for l in dec if "QUIET_WAKE" in l]
    assert wakes, dec[-20:]
    assert "ended by 3 after" in wakes[-1], wakes
    slept = int(wakes[-1].rsplit("after ", 1)[1].split()[0])
    assert slept >= 1900, wakes  # time in Stop, measured on the RTC calendar

    # NODE_STATUS shows the state go to QUIET (08) and back to RUNNING (01)
    states = [l.split()[1][:2] for l in lines if l.startswith("ST ")]
    assert "08" in states, states
    assert "01" in states[states.index("08"):], states
