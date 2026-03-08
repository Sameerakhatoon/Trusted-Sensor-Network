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
