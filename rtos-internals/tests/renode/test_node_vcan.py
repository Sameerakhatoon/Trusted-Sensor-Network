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
