"""The product image in Renode bridged to the host's vcan0 (whole-system
emulation path, 05-emulator-first-plan): Renode CAN hub plus one SocketCAN
bridge (only one per interface, or frames echo forever).

- Telemetry seen by python-can on vcan0, as repo 4's gatewayd sees it.
- UDS through the kernel's can-isotp sockets and udsoncan, the same stack
  repo 4 uses (T-RENODE-02 over SocketCAN).

Skipped when vcan0 is missing ("pending vcan").
@verifies FW-CAN-01 FW-CAN-03 FW-UDS-01 FW-UDS-03 FW-ISOTP-01
"""
import os
import subprocess
import sys
import tempfile
import time

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ELF = os.path.join(ROOT, "build", "stm32f407", "app", "node_slotA.elf")
R1 = os.path.join(ROOT, "third_party", "stm32-bare-metal")
sys.path.insert(0, os.path.join(ROOT, "tools", "candefs"))
import node_defs as nd  # noqa: E402


def have_vcan():
    return subprocess.run(["ip", "link", "show", "vcan0"], capture_output=True).returncode == 0


pytestmark = pytest.mark.skipif(not have_vcan() or not os.path.exists(ELF),
                                reason="pending vcan (vcan0 missing) or no stm32f407 build")


@pytest.fixture(scope="module")
def node():
    d = tempfile.mkdtemp(prefix="ri-vcan-")
    script = os.path.join(d, "run.resc")
    with open(script, "w") as fh:
        fh.write(f'''mach create "node"
include @{R1}/tests/renode/models/bm_types.resc
machine LoadPlatformDescription @{R1}/tests/renode/bm-node.repl
include @{R1}/tests/renode/models/bm_models.resc
sysbus LoadELF @{ELF}
cpu VectorTableOffset 0x08020200
emulation CreateCANHub "canHub"
connector Connect sysbus.can1 canHub
machine CreateSocketCANBridge "canBridge"
connector Connect canBridge canHub
start
''')
    p = subprocess.Popen(["renode", "--disable-xwt", "--console", "-e", f"include @{script}"],
                         stdout=open(os.path.join(d, "renode.log"), "w"), stderr=subprocess.STDOUT, cwd=R1,
                         stdin=subprocess.PIPE)  # an open stdin keeps --console alive
    yield p
    p.terminate()
    try:
        p.wait(20)
    except subprocess.TimeoutExpired:
        p.kill()


def test_telemetry_on_vcan0(node):
    import can
    bus = can.Bus(interface="socketcan", channel="vcan0")
    seen, end = {}, time.time() + 90
    try:
        while time.time() < end and len(seen.get("NODE_STATUS", [])) < 2:  # emulation can lag
            m = bus.recv(1.0)
            if m is None:
                continue
            u = nd.unpack(m.arbitration_id, bytes(m.data))
            if u is not None:
                assert u["crc_ok"], hex(m.arbitration_id)
                seen.setdefault(u["name"], []).append(u)
    finally:
        bus.shutdown()
    assert seen.get("NODE_STATUS"), "no NODE_STATUS on vcan0 within 90 s"
    assert seen.get("ACC_SUMMARY")
    assert seen["NODE_STATUS"][-1]["node"] == 1


def test_uds_over_kernel_isotp(node):
    import isotp
    import udsoncan
    from udsoncan.client import Client
    from udsoncan.connections import IsoTPSocketConnection
    time.sleep(2)
    addr = isotp.Address(isotp.AddressingMode.Normal_11bits, txid=0x7E0, rxid=0x7E8)
    conn = IsoTPSocketConnection("vcan0", addr)
    cfg = dict(udsoncan.configs.default_client_config)
    cfg["p2_timeout"] = 5.0  # emulated time can lag the host clock (record in the report)
    cfg["request_timeout"] = 10.0
    # The node announces P2 = 50 ms in its 0x50 response; udsoncan would adopt
    # it, and an emulated node lags host time on a loaded machine. On the bench
    # (T-HIL-02) the server timing is used.
    cfg["use_server_timing"] = False

    class Raw(udsoncan.DidCodec):
        def decode(self, payload):
            return payload

        def __len__(self):
            raise udsoncan.DidCodec.ReadAllRemainingData

    cfg["data_identifiers"] = {0xF186: Raw, 0xFD20: Raw, 0xF189: Raw}
    with Client(conn, config=cfg) as c:
        r = c.change_session(3)
        assert r.positive
        assert c.read_data_by_identifier(0xF186).service_data.values[0xF186] == b"\x03"
        timing = c.read_data_by_identifier(0xFD20).service_data.values[0xFD20]
        assert timing[0] == 1 and timing[1] == 8 and len(timing) == 2 + 16 * 8  # multi-frame
        c.change_session(1)


LAUNCHER = os.path.join(ROOT, "tools", "renode", "node_vcan.py")


@pytest.mark.skipif(subprocess.run(["ip", "link", "show", "vcan1"], capture_output=True).returncode != 0,
                    reason="pending vcan (vcan1 missing)")
def test_launcher_two_nodes_through_the_bootloader_on_vcan1():
    """tools/renode/node_vcan.py, the one-command start for the whole-system
    run (M13e): nodes 2 and 3 behind repo 2's bootloader on vcan1, each with
    its number from a CONFIG record, both visible to a host socket."""
    import can
    p = subprocess.Popen([sys.executable, LAUNCHER, "--vcan", "vcan1", "--node", "2", "--node", "3",
                          "--seconds", "150"], stdout=subprocess.PIPE, text=True)
    try:
        assert "READY" in p.stdout.readline()
        bus = can.Bus(interface="socketcan", channel="vcan1")
        nodes, end = set(), time.time() + 120
        try:
            while time.time() < end and nodes != {2, 3}:
                m = bus.recv(1.0)
                if m is None:
                    continue
                u = nd.unpack(m.arbitration_id, bytes(m.data))
                if u is not None and u["name"] == "NODE_STATUS":
                    assert u["crc_ok"]
                    nodes.add(u["node"])
        finally:
            bus.shutdown()
        assert nodes == {2, 3}, nodes
    finally:
        p.terminate()
        p.wait(60)


@pytest.mark.skipif(subprocess.run(["ip", "link", "show", "vcan1"], capture_output=True).returncode != 0,
                    reason="pending vcan (vcan1 missing)")
def test_launcher_resets_one_node_and_keeps_its_flash():
    """M13e "node reset during the download": a line "reset 2" on the
    launcher's stdin resets node 2 only (a machine reset, flash kept). Node 2
    boots again through repo 2's bootloader, which needs its slots and boot
    store to have survived, and comes back on the bus; node 1 never resets."""
    import can
    d = tempfile.mkdtemp(prefix="ri-reset-")
    p = subprocess.Popen([sys.executable, LAUNCHER, "--vcan", "vcan1", "--node", "1", "--node", "2",
                          "--log-dir", d, "--seconds", "300"],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def wait_status(bus, node, timeout):
        end = time.time() + timeout
        while time.time() < end:
            m = bus.recv(1.0)
            if m is None:
                continue
            u = nd.unpack(m.arbitration_id, bytes(m.data))
            if u is not None and u["name"] == "NODE_STATUS" and u["node"] == node:
                return u
        return None

    def banners(n):
        with open(os.path.join(d, f"node{n}.uart"), "rb") as fh:
            return fh.read().count(b"rtos-internals node firmware")

    try:
        assert "READY" in p.stdout.readline()
        bus = can.Bus(interface="socketcan", channel="vcan1")
        try:
            assert wait_status(bus, 2, 120) is not None
            assert wait_status(bus, 1, 60) is not None
            p.stdin.write("reset 2\n")
            p.stdin.flush()
            assert p.stdout.readline().strip() == "RESET 2"
            end = time.time() + 120
            while time.time() < end and banners(2) < 2:
                time.sleep(1)
            assert banners(2) == 2, "node 2 did not boot again"
            u = wait_status(bus, 2, 120)
            assert u is not None and u["signals"]["node_state"] == "RUNNING"
            assert banners(1) == 1, "node 1 was reset too"
        finally:
            bus.shutdown()
    finally:
        p.terminate()
        p.wait(60)


def _quiet_wakes(d):
    sys.path.insert(0, os.path.join(ROOT, "tools", "logdec"))
    import logdec
    with open(os.path.join(d, "node2.uart"), "rb") as fh:
        ub = fh.read()
    lines, _ = logdec.decode_stream(ub.split(bytes([13, 10]), 1)[-1], logdec.load_events())
    return sum("QUIET_WAKE" in l for l in lines)


def _isotp(channel, node):
    import isotp
    s = isotp.socket()
    s.set_opts(txpad=0xCC)
    s.bind(channel, isotp.Address(isotp.AddressingMode.Normal_11bits,
                                  txid=0x7E0 + node - 1, rxid=0x7E8 + node - 1))
    return s


def _uds(s, req, timeout=20.0):
    import select
    s.send(bytes(req))
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([s._socket], [], [], 0.5)
        if r:
            rsp = s.recv()
            if rsp is not None and not (len(rsp) == 3 and rsp[0] == 0x7F and rsp[2] == 0x78):
                return rsp
    return None


@pytest.mark.skipif(subprocess.run(["ip", "link", "show", "vcan1"], capture_output=True).returncode != 0,
                    reason="pending vcan (vcan1 missing)")
def test_quiet_mode_stop_and_wake_on_vcan1():
    """FW-PWR-05, RID 0xFF02, over UDS on a kernel ISO-TP socket on vcan1
    against node 2 behind repo 2's bootloader:
    1. quiet for 3 s: NODE_STATUS QUIET, then silence, then the timeout wakes
       the node and telemetry resumes;
    2. quiet until woken: a frame is sent on vcan1 and is expected to be lost
       (it only wakes the core). In Renode 1.17 a CAN frame does not reach
       EXTI 0 through PD0 (repo 1's difference 31), so the launcher makes the
       transceiver's falling edge on EXTI 0 ("can-edge 2"); on the board the
       frame's start bit does it (T-HIL power tests). The node returns
       RUNNING, telemetry resumes, and the results report a CAN wake.
    The node's log shows both quiet periods with time slept in Stop."""
    import can
    d = tempfile.mkdtemp(prefix="ri-quiet-")
    p = subprocess.Popen([sys.executable, LAUNCHER, "--vcan", "vcan1", "--node", "2", "--log-dir", d,
                          "--seconds", "600"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    bus = None
    s = None

    def status(timeout, want=None):
        end = time.time() + timeout
        while time.time() < end:
            m = bus.recv(0.5)
            if m is None:
                continue
            u = nd.unpack(m.arbitration_id, bytes(m.data))
            if u is not None and u["name"] == "NODE_STATUS" and u["node"] == 2:
                if want is None or u["signals"]["node_state"] == want:
                    return u
        return None

    def until_running(timeout):
        """Frames from node 2 until NODE_STATUS is RUNNING again: the node in
        Stop sends nothing in between (Renode fast-forwards virtual time
        while the core sleeps, so host-time silence says little)."""
        between, end = [], time.time() + timeout
        while time.time() < end:
            m = bus.recv(0.5)
            if m is None:
                continue
            u = nd.unpack(m.arbitration_id, bytes(m.data))
            if u is None or u.get("node") != 2:
                continue
            if u["name"] == "NODE_STATUS" and u["signals"]["node_state"] == "RUNNING":
                return between
            between.append(u["name"])
        return None

    def silent_for(seconds):
        """No frame from node 2 for this long (host time)."""
        end = time.time() + seconds
        while time.time() < end:
            m = bus.recv(0.2)
            if m is not None:
                u = nd.unpack(m.arbitration_id, bytes(m.data))
                if u is not None and u.get("node") == 2:
                    return False
        return True

    def telemetry(timeout):
        end = time.time() + timeout
        while time.time() < end:
            m = bus.recv(0.5)
            if m is not None:
                u = nd.unpack(m.arbitration_id, bytes(m.data))
                if u is not None and u["name"] == "ACC_SUMMARY" and u["node"] == 2:
                    return u
        return None

    try:
        assert "READY" in p.stdout.readline()
        bus = can.Bus(interface="socketcan", channel="vcan1")
        s = _isotp("vcan1", 2)
        assert status(180, "RUNNING") is not None, "node 2 never ran"
        assert _uds(s, [0x10, 0x03])[:2] == bytes([0x50, 0x03])
        # 1. timeout wake
        assert _uds(s, [0x31, 0x01, 0xFF, 0x02, 0x00, 0x03]) == bytes([0x71, 0x01, 0xFF, 0x02, 0x00])
        assert status(30, "QUIET") is not None, "no NODE_STATUS QUIET"
        between = until_running(120)
        assert between is not None, "no wake on the timeout"
        assert between == [], between  # nothing from node 2 while it slept
        assert telemetry(30) is not None, "telemetry did not resume"
        # 2. CAN wake
        assert _uds(s, [0x10, 0x03])[:2] == bytes([0x50, 0x03])
        assert _uds(s, [0x31, 0x01, 0xFF, 0x02, 0x00, 0x00]) == bytes([0x71, 0x01, 0xFF, 0x02, 0x00])
        assert status(30, "QUIET") is not None
        assert silent_for(5.0), "node 2 woke without a frame"
        hb = nd.pack("GW_HEARTBEAT", counter=1, gw_time_s=1, gw_state=1)
        bus.send(can.Message(arbitration_id=hb[0], data=hb[1], is_extended_id=False))  # lost
        p.stdin.write("can-edge 2\n")
        p.stdin.flush()
        assert p.stdout.readline().strip() == "CAN-EDGE 2"
        assert status(120, "RUNNING") is not None, "no wake on CAN"
        assert telemetry(30) is not None
        assert _uds(s, [0x10, 0x03])[:2] == bytes([0x50, 0x03])
        r = _uds(s, [0x31, 0x03, 0xFF, 0x02])
        assert r[:5] == bytes([0x71, 0x03, 0xFF, 0x02, 0x00]) and r[5] == 1, r  # awake, woken by CAN
        # 3. motion wake: the LIS3DSH model has no motion state machine, so the
        # launcher makes the rising edge INT2 gives on EXTI 1 on the board
        assert _uds(s, [0x10, 0x03])[:2] == bytes([0x50, 0x03])
        assert _uds(s, [0x31, 0x01, 0xFF, 0x02, 0x00, 0x00]) == bytes([0x71, 0x01, 0xFF, 0x02, 0x00])
        assert status(30, "QUIET") is not None
        assert silent_for(3.0), "node 2 woke without motion"
        p.stdin.write("motion 2\n")
        p.stdin.flush()
        assert p.stdout.readline().strip() == "MOTION 2"
        assert status(120, "RUNNING") is not None, "no wake on motion"
        assert telemetry(30) is not None
        assert _uds(s, [0x10, 0x03])[:2] == bytes([0x50, 0x03])
        r = _uds(s, [0x31, 0x03, 0xFF, 0x02])
        assert r[:5] == bytes([0x71, 0x03, 0xFF, 0x02, 0x00]) and r[5] == 2, r  # woken by motion
        end = time.time() + 60  # the logger flushes once a second of node time
        while time.time() < end:
            with open(os.path.join(d, "node2.uart"), "rb") as fh:
                if fh.read().count(b"\x00") and _quiet_wakes(d) >= 3:
                    break
            time.sleep(1)
    finally:
        if s is not None:
            s.close()
        if bus is not None:
            bus.shutdown()
        p.terminate()
        p.wait(60)
    sys.path.insert(0, os.path.join(ROOT, "tools", "logdec"))
    import logdec
    ub = open(os.path.join(d, "node2.uart"), "rb").read()
    lines, _ = logdec.decode_stream(ub.split(bytes([13, 10]), 1)[1], logdec.load_events())
    wakes = [l for l in lines if "QUIET_WAKE" in l]
    assert len(wakes) == 3, lines
    assert "ended by 3 after" in wakes[0] and "ended by 1 after" in wakes[1], wakes
    assert "ended by 2 after" in wakes[2], wakes
    slept = [int(w.rsplit("after ", 1)[1].split()[0]) for w in wakes]
    assert slept[0] >= 2900 and slept[1] > 0, slept  # time in Stop, from the RTC


def _download(s, img, slot_base, stop_after=None, on_stop=None):
    """The update over the kernel's ISO-TP socket, as the gateway does it.
    Returns the responses; stops after stop_after blocks and calls on_stop."""
    data = open(img, "rb").read()
    out = [_uds(s, [0x10, 0x02]), _uds(s, [0x31, 0x01, 0xFF, 0x00], timeout=60),
           _uds(s, [0x34, 0x00, 0x44] + list(slot_base.to_bytes(4, "big")) +
                list(len(data).to_bytes(4, "big")))]
    for i in range(0, len(data), 2048):
        n = i // 2048 + 1
        r = _uds(s, [0x36, n & 0xFF] + list(data[i:i + 2048]), timeout=30)
        out.append(r)
        if r is None or r[0] != 0x76:
            return out
        if stop_after is not None and n == stop_after:
            on_stop()
            return out
    out.append(_uds(s, [0x37]))
    out.append(_uds(s, [0x31, 0x01, 0xFF, 0x01], timeout=60))
    return out


@pytest.mark.skipif(subprocess.run(["ip", "link", "show", "vcan1"], capture_output=True).returncode != 0,
                    reason="pending vcan (vcan1 missing)")
@pytest.mark.xfail(reason="E14 (emulation limit, pending hardware): the full ISO-TP download "
                          "over Renode's SocketCAN bridge overruns the bxCAN RX FIFO. "
                          "Wall-clock frames reach the emulated bxCAN in virtual-time bursts "
                          "the 3-deep hardware FIFO cannot absorb, so a consecutive frame is "
                          "lost (CAN_RX_LOSS FIFO overrun) and the node aborts on the sequence "
                          "gap (ISOTP_ABORT event 2). Forcing the host TX STmin to 1, 5 or "
                          "20 ms does not prevent it, and it is independent of nice. The "
                          "firmware path is correct and is covered in virtual time by "
                          "test_download_after_a_reset_mid_download, and on the board by "
                          "T-HIL-04 to T-HIL-06.",
                   strict=False)
def test_download_on_vcan_after_a_launcher_reset_mid_download():
    """M13e round 16, scenario 05, on the gateway's path: the launcher on
    vcan1, the update over the kernel's ISO-TP socket into slot B, the
    launcher's "reset 2" after 3 blocks, then a fresh download that must
    complete and pass the check.

    Expected to fail in emulation (E14). Renode's SocketCAN bridge delivers
    the gateway's wall-clock-paced frames to the emulated bxCAN in bursts on
    the node's virtual timeline, which overruns the 3-deep hardware RX FIFO
    during a sustained multi-frame download; the real 500 kbit/s bus serialises
    frames and the RX ISR drains the FIFO between them. The node-reset half of
    scenario 05 (reset mid-run, flash kept, reboot) passes on vcan in
    test_launcher_resets_one_node_and_keeps_its_flash, and the full download
    after a reset passes in virtual time in
    test_download_after_a_reset_mid_download."""
    d = tempfile.mkdtemp(prefix="ri-rst-")
    img = os.path.join(ROOT, "build", "stm32f407", "app", "node_slotB.tsn")
    p = subprocess.Popen([sys.executable, LAUNCHER, "--vcan", "vcan1", "--node", "2", "--log-dir", d,
                          "--seconds", "900"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    import can
    bus = s = None
    try:
        assert "READY" in p.stdout.readline()
        bus = can.Bus(interface="socketcan", channel="vcan1")
        s = _isotp("vcan1", 2)

        def running(timeout):
            end = time.time() + timeout
            while time.time() < end:
                m = bus.recv(0.5)
                if m is not None:
                    u = nd.unpack(m.arbitration_id, bytes(m.data))
                    if u and u["name"] == "NODE_STATUS" and u["node"] == 2 and \
                            u["signals"]["node_state"] == "RUNNING":
                        return True
            return False

        assert running(180)
        time.sleep(30)  # let the node settle; does not cure the E14 FIFO overrun (see docstring)

        def reset():
            p.stdin.write("reset 2\n")
            p.stdin.flush()
            assert p.stdout.readline().strip() == "RESET 2"

        first = _download(s, img, 0x08080000, stop_after=3, on_stop=reset)
        assert [r[0] for r in first[3:]] == [0x76, 0x76, 0x76], first
        assert running(180), "no NODE_STATUS RUNNING after the reset"
        time.sleep(30)
        second = _download(s, img, 0x08080000)
        blocks = [r for r in second[3:-2]]
        assert all(r is not None and r[0] == 0x76 for r in blocks), [r and r[:3] for r in blocks]
        assert second[-2] == bytes([0x77]), second[-2]
        assert second[-1] == bytes([0x71, 0x01, 0xFF, 0x01, 0x00]), second[-1]
    finally:
        if s is not None:
            s.close()
        if bus is not None:
            bus.shutdown()
        p.terminate()
        p.wait(60)
