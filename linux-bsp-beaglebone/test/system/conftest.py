# SPDX-License-Identifier: Apache-2.0
"""M13e: the whole system in emulation, one gateway boot for every scenario.

    host vcan0  <->  QEMU gateway (can-host-socketcan: can0 and can1)
                <->  Renode nodes 1 and 2 behind repo 2's bootloader
                     (repo 3's tools/renode/node_vcan.py, one SocketCAN bridge)

The gateway is the production QEMU image with three test-only changes made
to a copy of its SD card, never to the build:

- /etc/gatewayd/node-keys holds repo 2's dev roots 0 and 1, which sign the
  node images repo 3 builds, and a rogue root in slot 2, which the nodes do
  not trust (the "signed, but not by a key the node accepts" scenario);
- /data/m13 holds repo 3's signed slot A and B builds, a tampered B and a
  rogue-signed B;
- the test vector key the plain QEMU image trusts is removed.

Paths: $GW_REPO2 (default ~/embedded/secure-bootloader), $GW_REPO3 (default
~/embedded/rtos-internals). Everything is skipped, with the reason, when a
piece is missing: no vcan0, no QEMU image, no node build, no Renode.
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys
import time

import pytest

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(REPO / "test/qemu"))
import gwqemu  # noqa: E402

IMAGES = pathlib.Path(os.environ.get("GW_QEMU_IMAGES",
                                     os.path.expanduser("~/bsp-build/out/qemu_arm_gateway/images")))
REPO2 = pathlib.Path(os.environ.get("GW_REPO2", os.path.expanduser("~/embedded/secure-bootloader")))
REPO3 = pathlib.Path(os.environ.get("GW_REPO3", os.path.expanduser("~/embedded/rtos-internals")))
VCAN = os.environ.get("GW_SYSTEM_VCAN", "vcan0")
# node numbers to start; node 1 is the one updated, so it must be present
NODES = [int(n) for n in os.environ.get("GW_SYSTEM_NODES", "1,2").split(",")]
NODE_APP = REPO3 / "build/stm32f407/app"
LAUNCHER = REPO3 / "tools/renode/node_vcan.py"
TSNSIGN = REPO3 / "third_party/secure-bootloader/tools/tsnsign"
PY = os.path.expanduser("~/embedded/.venv/bin/python")
LOGDIR = pathlib.Path(os.environ.get("GW_TEST_LOGS", os.path.expanduser("~/bsp-build/test-logs"))) / "system"
GUEST_DIR = "/data/m13"
# Host seconds the gateway waits for the node's confirmation. The image's
# 150 s is repo 2's 120 s trial deadline plus 30 s of real time; an emulated
# node behind an emulated bootloader runs well below real time on a loaded
# host, so the test gateway waits longer.
CONFIRM_TIMEOUT_S = int(os.environ.get("GW_SYSTEM_CONFIRM_TIMEOUT", "1200"))
P2_MIN_MS = int(os.environ.get("GW_SYSTEM_P2_MIN_MS", "2000"))


def _missing():
    if subprocess.run(["ip", "link", "show", VCAN], capture_output=True).returncode != 0:
        return f"pending vcan ({VCAN} missing)"
    if shutil.which("renode") is None:
        return "renode not installed"
    for p in (IMAGES / "sdcard.img", LAUNCHER, NODE_APP / "node_slotA.tsn", NODE_APP / "node_slotB.tsn",
              NODE_APP / "node_slotA.elf", REPO2 / "keys/dev/roots.json", TSNSIGN):
        if not p.exists():
            return f"missing {p}"
    return None


def tsnsign(*args, cwd):
    # cwd: tsnsign appends to signing-log.jsonl in its working directory
    env = dict(os.environ, PYTHONPATH=str(TSNSIGN))
    r = subprocess.run([PY, "-m", "tsnsign", *map(str, args)], capture_output=True, text=True,
                       env=env, cwd=cwd)
    assert r.returncode == 0, r.stdout + r.stderr
    return r.stdout


def make_test_images(work):
    """The images the scenarios send, all built from repo 3's slot B."""
    a, b = NODE_APP / "node_slotA.tsn", NODE_APP / "node_slotB.tsn"
    shutil.copy(a, work / "node_slotA.tsn")
    shutil.copy(b, work / "node_slotB.tsn")
    # one flipped byte in the signed body: the gateway's own check refuses it
    data = bytearray(b.read_bytes())
    data[len(data) // 2] ^= 0x01
    (work / "tampered_slotB.tsn").write_bytes(bytes(data))
    # a rogue root (in the gateway's slot 2 only) certifies a rogue image key;
    # the gateway accepts the chain, the node's own root table does not
    tsnsign("keygen", "--type", "root", "--dev", "--out", work / "rogue-root.pem", cwd=work)
    tsnsign("keygen", "--type", "image", "--dev", "--out", work / "rogue-image.pem", cwd=work)
    tsnsign("cert", "--root", work / "rogue-root.pem", "--root-index", 2, "--pub",
            work / "rogue-image.pub", "--serial", 77, "--usage", "app", "--dev",
            "--out", work / "rogue-image.kcrt", cwd=work)
    # slot A build: after the good update the node runs B, so A is what the
    # gateway sends next; counter 3 is above the floor B raised (2)
    tsnsign("sign", "--key", work / "rogue-image.pem", "--cert", work / "rogue-image.kcrt",
            "--slot", "A", "--version", "0.2.0+3", "--counter", 3, "--trial-deadline", 120,
            "--in", NODE_APP / "node_slotA.elf", "--out", work / "rogue_slotA.tsn", cwd=work)
    # a good slot A at counter 3 (repo 2's dev image key, as repo 3 signs its
    # builds): the image interrupted by a node reset, then sent again
    keys = TSNSIGN.parents[1] / "keys/dev"
    tsnsign("sign", "--key", keys / "dev-image-k1.pem", "--cert", keys / "dev-image-k1.kcrt",
            "--slot", "A", "--version", "0.2.0+3", "--counter", 3, "--trial-deadline", 120,
            "--in", NODE_APP / "node_slotA.elf", "--out", work / "good3_slotA.tsn", cwd=work)
    roots = json.loads((REPO2 / "keys/dev/roots.json").read_text())["roots"]
    rogue = (work / "rogue-root.pub").read_text().strip()
    for i, hexkey in enumerate([roots[0], roots[1], rogue]):
        (work / f"root{i}.pub").write_text(hexkey + "\n")
    return work


def prepare_sd(work):
    sd = gwqemu.copy_sd(IMAGES, work / "sdcard.img")
    keys = "/etc/gatewayd/node-keys"
    conf = "/etc/gatewayd/gatewayd.conf"
    text = gwqemu.read_file(sd, 2, conf).decode()
    lines = [f"confirm_timeout_s = {CONFIRM_TIMEOUT_S}" if l.startswith("confirm_timeout_s") else l
             for l in text.splitlines()]
    # P2 floor: the node announces 50 ms, which an emulated node on a loaded
    # host misses part-way through a download (round 8, block 30 of 35)
    lines.append(f"uds_p2_min_ms = {P2_MIN_MS}")
    text = "\n".join(lines) + "\n"
    assert f"confirm_timeout_s = {CONFIRM_TIMEOUT_S}" in text
    (work / "gatewayd.conf").write_text(text)
    cmds = [f"rm {keys}/root0.pub", f"rm {keys}/TEST-KEY-ONLY", f"rm {conf}",
            f"write {work}/gatewayd.conf {conf}"]
    cmds += [f"write {work}/root{i}.pub {keys}/root{i}.pub" for i in range(3)]
    for part in (2, 3):                      # both slots, whichever boots
        gwqemu.debugfs(sd, part, cmds)
    files = ["node_slotA.tsn", "node_slotB.tsn", "tampered_slotB.tsn", "rogue_slotA.tsn",
             "good3_slotA.tsn"]
    gwqemu.debugfs(sd, 4, ["mkdir m13"] + [f"write {work}/{f} m13/{f}" for f in files])
    return sd


@pytest.fixture(scope="session")
def system(tmp_path_factory):
    why = _missing()
    if why:
        pytest.skip(why)
    LOGDIR.mkdir(parents=True, exist_ok=True)
    work = make_test_images(tmp_path_factory.mktemp("m13"))
    sd = prepare_sd(work)
    # run-qemu.sh joins QEMU's CAN bus (both kvaser cards) to the host interface.
    # The gateway boots first and the nodes start once it has settled: the
    # emulated SD card is slow enough without two Renode machines competing
    # for the host while it boots.
    gw = gwqemu.Gateway(IMAGES, sd=sd, log=str(LOGDIR / "gateway.console.log"), vcan=VCAN)
    nodes = None
    gw.start()
    try:
        gw.wait_login()
        node_args = [a for n in NODES for a in ("--node", str(n))]
        nodes = subprocess.Popen([PY, str(LAUNCHER), "--vcan", VCAN, *node_args,
                                  "--log-dir", str(LOGDIR / "nodes")],
                                 stdin=subprocess.PIPE,  # "reset N" lines (repo 3's reset hook)
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                 cwd=REPO3)
        line = nodes.stdout.readline()
        assert "READY" in line, line
        yield Rig(gw, nodes, work)
    finally:
        try:   # the gateway's side of every scenario, for the report
            out, _ = gw.run("journalctl -b --no-pager -o short-monotonic -t gatewayd", timeout=120)
            (LOGDIR / "gatewayd.journal").write_text(out)
            # systemd's own lines about the unit (watchdog kills, restarts)
            # and the whole boot, for what -t gatewayd cannot show
            out, _ = gw.run("systemctl status gatewayd --no-pager -l; "
                            "journalctl -b --no-pager -o short-monotonic -u gatewayd", timeout=120)
            (LOGDIR / "gatewayd.unit.log").write_text(out)
            out, _ = gw.run("journalctl -b --no-pager -o short-monotonic | tail -n 3000", timeout=300)
            (LOGDIR / "boot.journal").write_text(out)
        except Exception as e:  # a dead console must not hide the test result
            (LOGDIR / "gatewayd.journal").write_text(f"journal not captured: {e}\n")
        gw.stop()
        if nodes:
            nodes.terminate()
            try:
                nodes.wait(60)
            except subprocess.TimeoutExpired:
                nodes.kill()


def launcher_can_reset():
    r = subprocess.run([PY, str(LAUNCHER), "--help"], capture_output=True, text=True, cwd=REPO3)
    return "reset" in (r.stdout + r.stderr).lower()


class Rig:
    def __init__(self, gw, nodes, work):
        self.gw, self.nodes, self.work = gw, nodes, work
        self.node_numbers = NODES

    def can_reset(self):
        return launcher_can_reset()

    def reset_node(self, n, timeout=60):
        """A power cycle of one node that keeps its flash (repo 3's launcher:
        "reset N" on stdin, answered "RESET N" on stdout)."""
        import select
        self.nodes.stdin.write(f"reset {n}\n")
        self.nodes.stdin.flush()
        end = time.time() + timeout
        while time.time() < end:
            r, _, _ = select.select([self.nodes.stdout], [], [], 1.0)
            if r and self.nodes.stdout.readline().strip() == f"RESET {n}":
                return
        raise AssertionError(f"launcher did not confirm the reset of node {n}")

    def status(self):
        return self.gw.json("gwctl status")

    def node(self, n):
        for x in self.status()["nodes"]:
            if x["node"] == n:
                return x
        return None

    def wait_node(self, n, pred, timeout):
        end = time.time() + timeout
        last = None
        while time.time() < end:
            last = self.node(n)
            if last and pred(last):
                return last
            time.sleep(5)
        raise AssertionError(f"node {n}: condition not met in {timeout} s, last {last}")

    def update(self, n, a, b, timeout):
        """Start an update and wait for its final state; returns the progress
        JSON, or {"state": "REJECTED", ...} when gwctl refuses at the start."""
        out, rc = self.gw.run(f"gwctl update --node {n} {GUEST_DIR}/{a} {GUEST_DIR}/{b}")
        if rc != 0:
            return {"state": "REJECTED", "result": "refused at start", "out": out}
        end = time.time() + timeout
        last = None
        while time.time() < end:
            last = self.gw.json(f"gwctl progress --node {n}")
            if last.get("state") in ("DONE", "FAILED", "REJECTED"):
                return last
            time.sleep(10)
        raise AssertionError(f"node {n}: update not finished in {timeout} s, last {last}")
