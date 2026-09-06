# SPDX-License-Identifier: Apache-2.0
"""gatewayd on the host's vcan0 against node_sim.py, with the real kernel
SocketCAN and CAN_ISOTP sockets (the host part of M5e and M6e).

Both processes share vcan0: gatewayd sends UDS requests on 0x7E0+i and
listens on 0x7E8+i, node_sim the other way round, and telemetry goes over
CAN_RAW. Needs vcan0 and can-isotp on the host (marker vcan) and the host
build of gatewayd in $GW_HOST_BUILD (default ~/bsp-build/gw-host).
"""
import json
import os
import pathlib
import socket
import subprocess
import sys
import time

import pytest

pytestmark = pytest.mark.vcan
REPO = pathlib.Path(__file__).resolve().parents[2]
BUILD = pathlib.Path(os.environ.get("GW_HOST_BUILD", os.path.expanduser("~/bsp-build/gw-host")))
IMAGES = REPO / "gatewayd/tests/vectors/images"


@pytest.fixture
def gw(tmp_path):
    if not (BUILD / "gatewayd").exists():
        pytest.skip("gatewayd host build missing")
    keys = tmp_path / "keys"
    keys.mkdir()
    (keys / "root0.pub").write_text((IMAGES / "root0.pub").read_text())
    ctl = tmp_path / "ctl"
    conf = tmp_path / "gatewayd.conf"
    conf.write_text(f"""can_if = vcan0
db = {tmp_path}/telemetry.db
ctl = {ctl}
admin_group = nogroup
node_keys = {keys}
sysfs_root = {tmp_path}/sys
confirm_timeout_s = 40
""")
    log = open(tmp_path / "gatewayd.log", "w")
    # GW_LOG_STDERR: the log goes to the file the tests read, not the
    # build machine's journal
    d = subprocess.Popen([str(BUILD / "gatewayd"), "-c", str(conf)], stdout=log, stderr=log,
                         env=dict(os.environ, GW_LOG_STDERR="1"))
    for _ in range(50):
        if ctl.exists():
            break
        time.sleep(0.1)

    class G:
        def ctl(self, *args):
            r = subprocess.run([str(BUILD / "gwctl"), "-s", str(ctl), *args],
                               capture_output=True, text=True, timeout=600)
            return json.loads(r.stdout.strip().splitlines()[0]) if r.stdout.strip() else {}

        def log(self):
            return (tmp_path / "gatewayd.log").read_text()

        db = tmp_path / "telemetry.db"
        ctl_path = tmp_path / "ctl"   # (inside the class, ctl is the method)

    yield G()
    d.terminate()
    d.wait(10)


def node_sim(*args):
    """Start the simulator and wait until its sockets are bound: an update
    sent earlier meets a silent node, and gatewayd rightly gives up after
    three P2 timeouts (the first version of this test raced it)."""
    p = subprocess.Popen([sys.executable, str(REPO / "tools/node_sim.py"), "--iface", "vcan0", *args],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    line = p.stdout.readline()
    assert line.startswith("node_sim: nodes"), line
    return p


def wait_done(g, node, limit=300):
    end = time.time() + limit
    while time.time() < end:
        p = g.ctl("progress", "--node", str(node))
        if p.get("state") in ("DONE", "FAILED", "REJECTED"):
            return p
        time.sleep(1)
    return p


def test_telemetry_on_vcan(gw):
    sim = node_sim("--nodes", "1,2", "--duration", "8")
    time.sleep(6)
    t = gw.ctl("telemetry", "--node", "1")
    st = gw.ctl("status")
    sim.wait(10)
    assert abs(t["messages"]["ENV"]["temperature"] - 23.45) < 1e-6
    assert {n["node"] for n in st["nodes"]} == {1, 2}
    assert all(n["bad_crc"] == 0 for n in st["nodes"])


def test_update_two_nodes_on_vcan(gw):
    sim = node_sim("--nodes", "1,2", "--confirm-after", "3")
    try:
        for n in (1, 2):
            r = gw.ctl("update", "--node", str(n), str(IMAGES / "v130-a.simg"), str(IMAGES / "v130-b.simg"))
            assert r.get("ok") is True, r
        res = [wait_done(gw, n) for n in (1, 2)]
    finally:
        sim.terminate()
    out = sim.communicate()[0]
    assert all(r.get("result") == "success" for r in res), (res, gw.log()[-3000:])
    assert out.count("image for slot B received") == 2


def test_faults_on_vcan(gw):
    sim = node_sim("--nodes", "1", "--erase-78", "2", "--drop-block", "2", "--nrc", "34:21:2",
                   "--confirm-after", "3")
    try:
        gw.ctl("update", "--node", "1", str(IMAGES / "v130-a.simg"), str(IMAGES / "v130-b.simg"))
        r = wait_done(gw, 1)
    finally:
        sim.terminate()
    assert r.get("result") == "success", (r, gw.log()[-3000:])


def test_tampered_image_sends_nothing(gw):
    s = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
    s.bind(("vcan0",))
    s.settimeout(0.2)
    gw.ctl("update", "--node", "1", str(IMAGES / "tampered-a.simg"))
    r = wait_done(gw, 1, 10)
    seen = []
    end = time.time() + 2
    while time.time() < end:
        try:
            cid = int.from_bytes(s.recv(16)[:4], "little") & 0x7FF
            seen.append(cid)
        except socket.timeout:
            pass
    assert r.get("result") == "rejected"
    assert not [c for c in seen if 0x7E0 <= c <= 0x7EF]


def frames_on_bus(seconds):
    """CAN ids seen on vcan0 for a while: {id: count}."""
    import can
    seen = {}
    bus = can.Bus(interface="socketcan", channel="vcan0")
    try:
        end = time.time() + seconds
        while time.time() < end:
            m = bus.recv(0.2)
            if m is not None:
                seen[m.arbitration_id] = seen.get(m.arbitration_id, 0) + 1
    finally:
        bus.shutdown()
    return seen


def wait_online(g, nodes, limit=20):
    end = time.time() + limit
    while time.time() < end:
        st = g.ctl("status")
        if {n["node"] for n in st.get("nodes", []) if n["live"] == "online"} >= set(nodes):
            return st
        time.sleep(0.5)
    raise AssertionError(f"nodes {nodes} not online: {st}")


def test_quiet_and_wake_on_vcan(gw):
    """Bus-wide quiet mode (quiet.h): gwctl quiet sends 0xFF02 to every node
    and pauses the gateway heartbeat; gwctl wake resumes it, and its first
    frame wakes the nodes."""
    sim = node_sim("--nodes", "1,2")
    try:
        wait_online(gw, [1, 2])
        r = gw.ctl("quiet")
        assert r["ok"] and r["quiet"] and r["nodes"] == [1, 2], r
        time.sleep(3)                       # the nodes' last QUIET status
        seen = frames_on_bus(4)
        assert seen.get(0x010, 0) == 0, seen                  # no heartbeat
        assert not any(i in seen for i in (0x201, 0x202)), seen  # nodes silent
        assert gw.ctl("status")["bus"]["quiet"] is True
        r = gw.ctl("wake")
        assert r["ok"] and r["was_quiet"], r
        seen = frames_on_bus(4)
        assert seen.get(0x010, 0) >= 2, seen                  # heartbeat back
        assert seen.get(0x201, 0) >= 1 and seen.get(0x202, 0) >= 1, seen
        st = gw.ctl("status")
        assert st["bus"]["quiet"] is False and st["bus"]["wakes"] == 1, st
        assert "BUS_QUIET" in gw.log() and "BUS_AWAKE" in gw.log()
    finally:
        sim.terminate()
        sim.wait(10)


def test_quiet_ends_on_a_node_timeout_on_vcan(gw):
    """A node's own timeout wakes it; its NODE_STATUS (state no longer QUIET)
    tells the gateway the bus is awake, and the heartbeat resumes."""
    sim = node_sim("--nodes", "1")
    try:
        wait_online(gw, [1])
        r = gw.ctl("quiet", "4")
        assert r["ok"] and r["timeout_s"] == 4, r
        time.sleep(2)
        assert gw.ctl("status")["bus"]["quiet"] is True
        end = time.time() + 15
        while time.time() < end and gw.ctl("status")["bus"]["quiet"]:
            time.sleep(0.5)
        st = gw.ctl("status")
        assert st["bus"]["quiet"] is False, st
        assert frames_on_bus(3).get(0x010, 0) >= 1
    finally:
        sim.terminate()
        sim.wait(10)


def test_quiet_refused_during_an_update(gw):
    sim = node_sim("--nodes", "1", "--confirm-after", "60")
    try:
        wait_online(gw, [1])
        gw.ctl("update", "--node", "1", str(IMAGES / "good-a.simg"), str(IMAGES / "good-b.simg"))
        r = gw.ctl("quiet")
        assert r.get("ok") is False and "update" in r.get("error", ""), r
    finally:
        gw.ctl("abort", "--node", "1")
        sim.terminate()
        sim.wait(10)


@pytest.mark.parametrize("layout", [2, 1, 0])
def test_crash_record_read_on_vcan(gw, layout):
    """gwctl crash reads DID 0xFD23 through the gateway and decodes repo 3's
    layout 2 (whole record), the older layout 1 (truncated) or no record."""
    sim = node_sim("--nodes", "1", "--crash-layout", str(layout))
    try:
        wait_online(gw, [1])
        r = subprocess.run([str(BUILD / "gwctl"), "-s", str(gw.ctl_path), "crash", "--node", "1"],
                           capture_output=True, text=True, timeout=60)
        out = json.loads(r.stdout.strip().splitlines()[-1])
        assert r.returncode == 0 and out["state"] == "done", (r.stdout, r.stderr)
        rec = out["record"]
        if layout == 0:
            assert rec["valid"] is False and rec["version"] == 2, rec
        else:
            assert rec["valid"] and rec["version"] == layout, rec
            assert rec["reason"] == "BusFault" and rec["pc"] == "0x0802a1f0", rec
            assert rec["truncated"] is (layout == 1), rec
            assert ("task" in rec) is (layout == 2), rec
    finally:
        sim.terminate()
        sim.wait(10)


def test_lost_flow_control_is_named_on_vcan(gw):
    """A node that vanishes mid-download: the kernel's ISO-TP socket reports
    ECOMM (no flow control within N_Bs) for the next multi-frame block, and
    the failure says so instead of a bare "no response" (repo 3 asked which
    side lost the frames in M13e round 16)."""
    # the node closes its ISO-TP socket after the first block: the second
    # block's first frame gets no flow control (good-b.simg is three blocks)
    sim = node_sim("--nodes", "1", "--vanish-after-blocks", "1")
    wait_online(gw, [1])
    gw.ctl("update", "--node", "1", str(IMAGES / "good-a.simg"), str(IMAGES / "good-b.simg"))
    p = wait_done(gw, 1, 120)
    sim.terminate()
    sim.wait(10)
    assert p["state"] == "FAILED", p
    assert "ECOMM" in p["why"], (p, gw.log()[-3000:])
