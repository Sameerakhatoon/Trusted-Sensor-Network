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
    d = subprocess.Popen([str(BUILD / "gatewayd"), "-c", str(conf)], stdout=log, stderr=log)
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
