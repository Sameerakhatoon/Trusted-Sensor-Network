# SPDX-License-Identifier: Apache-2.0
"""M13e scenarios, run in file order on one gateway boot (see conftest.py).

01 Telemetry from nodes 1 and 2 decoded by gatewayd into its store.
02 Bad signature, first line of defence: a tampered slot B image is refused
   by the gateway itself and never downloaded (GW-IMG-05).
03 A signed update of node 1 sent by the gateway over UDS through repo 2's
   real bootloader in Renode: trial boot, health confirm, and the new slot
   and security counter read back by an independent UDS reader.
04 Bad signature, second line of defence: a slot A image signed under a root
   the gateway trusts but the node does not is downloaded, refused by the
   node at RID 0xFF01, and the node stays on slot B.
05 A node reset (power cycle, flash kept) part-way through the download of
   a good slot A at counter 3: either the gateway recovers in place (10 02,
   erase again, repo 2's step 7) or, if its restarts run out, the update
   fails, the node comes back on its confirmed slot B and the same update
   sent again completes. Either way node 1 ends on slot A at counter 3.
   The reset half must pass: the node keeps its flash and returns on its
   confirmed slot, and the other node never resets. The full download after
   the reset may fail over vcan with ECOMM, repo 3's E14 (Renode's SocketCAN
   bridge bursts frames into the emulated bxCAN FIFO): that is reported as
   an expected failure, not a pass.

MQTT with mutual TLS is T-QEMU-11 and needs a broker in the emulated
network; it is reported separately.
"""
import os
import time

import pytest

pytestmark = [pytest.mark.system, pytest.mark.slow]

UPDATE_TIMEOUT = int(os.environ.get("GW_SYSTEM_UPDATE_TIMEOUT", "3600"))
VCAN = os.environ.get("GW_SYSTEM_VCAN", "vcan0")


def uds_read(vcan, node, dids, timeout=30.0, attempts=5):
    """uds_read_once with retries: the emulated node may be busy rebooting
    or lag host time right after an update."""
    import udsoncan.exceptions as ue
    for i in range(attempts):
        try:
            return uds_read_once(vcan, node, dids, timeout)
        except ue.NegativeResponseException:
            raise                      # an answer, not a lost frame
        except Exception:
            if i == attempts - 1:
                raise
            time.sleep(20)


def uds_read_once(vcan, node, dids, timeout):
    """Read DIDs from a node over kernel ISO-TP on the host, as an observer
    independent of the gateway (whose ISO-TP socket exists only during an
    update). Returns {did: bytes}."""
    import isotp
    import udsoncan
    from udsoncan.client import Client
    from udsoncan.connections import IsoTPSocketConnection

    class Raw(udsoncan.DidCodec):
        def decode(self, payload):
            return bytes(payload)

        def __len__(self):
            raise udsoncan.DidCodec.ReadAllRemainingData

    i = node - 1                                   # node index = node number - 1
    addr = isotp.Address(isotp.AddressingMode.Normal_11bits, txid=0x7E0 + i, rxid=0x7E8 + i)
    conn = IsoTPSocketConnection(vcan, addr)
    conn.tpsock.set_opts(txpad=0xCC)
    cfg = dict(udsoncan.configs.default_client_config)
    cfg["p2_timeout"] = 10.0         # emulated nodes lag host time on a loaded machine
    cfg["p2_star_timeout"] = 5.0     # contract P2* = 5,000 ms
    cfg["request_timeout"] = timeout
    cfg["use_server_timing"] = False
    cfg["data_identifiers"] = {d: Raw for d in dids}
    out = {}
    with Client(conn, config=cfg) as c:
        for d in dids:
            out[d] = c.read_data_by_identifier(d).service_data.values[d]
    return out


def samples(system):
    return int(system.gw.ok("sqlite3 /data/gatewayd/telemetry.db 'select count(*) from samples'"))


def test_m13e_01_telemetry_from_the_nodes(system):
    for n in system.node_numbers:     # GW_SYSTEM_NODES, default 1 and 2
        system.wait_node(n, lambda x: x["live"] == "online" and x["bad_crc"] == 0, timeout=900)
    t = system.gw.json("gwctl telemetry --node 1")
    assert "NODE_STATUS" in t["messages"], t
    assert len(t["messages"]) >= 2, t           # status plus at least one sensor message
    rows = samples(system)
    time.sleep(20)
    rows2 = samples(system)
    assert rows2 > rows > 0, (rows, rows2)
    system.gw.ok("journalctl -o verbose -t gatewayd --no-pager | grep -q SUBSYS=telemetry")
    # the application mirrors 0xFD10 (00-index.md; repo 3): 0x00
    # means application. Before that fix it answered NRC 0x31, which the
    # gateway still tolerates with an FD10_MISSING warning; this keeps the
    # gap from coming back.
    for n in system.node_numbers:
        assert uds_read(VCAN, n, [0xFD10])[0xFD10] == b"\x00", n


def test_m13e_02_tampered_image_refused_by_the_gateway(system):
    assert system.node(1)["slot"] == "A"
    r = system.update(1, "node_slotA.tsn", "tampered_slotB.tsn", 600)
    assert r["state"] == "REJECTED", r
    assert system.node(1)["slot"] == "A"


def test_m13e_03_signed_update_of_node_1(system):
    before = system.wait_node(1, lambda x: x["live"] == "online" and not x["updating"], timeout=600)
    assert before["slot"] == "A", before
    r = system.update(1, "node_slotA.tsn", "node_slotB.tsn", UPDATE_TIMEOUT)
    assert r["state"] == "DONE" and r["result"] == "success", r
    after = system.wait_node(1, lambda x: x["slot"] == "B" and not x["updating"], timeout=600)
    assert after["bad_crc"] == 0, after
    import udsoncan.exceptions as ue
    d, refused = {}, {}
    for did in [0xFD00] + list(range(0xFD20, 0xFD27)):
        try:
            d.update(uds_read(VCAN, 1, [did]))
        except ue.NegativeResponseException as e:
            refused[hex(did)] = str(e.response.code_name)
    # every one is defined in repo 3's uds-application.md (NRC 0x31 is for
    # unknown DIDs only)
    assert not refused, refused
    fd00 = d[0xFD00]
    # repo 2's 32-byte boot slot state: the node runs B, B confirmed, no
    # trial flag, security floor raised to B's counter (2)
    assert fd00[2] == 1 and fd00[4] == 0xA5, fd00.hex()
    assert fd00[27] & 0x20 == 0, fd00.hex()
    assert fd00[20:24] == (2).to_bytes(4, "big"), fd00.hex()
    for did in range(0xFD20, 0xFD27):
        assert len(d[did]) > 0, hex(did)


def test_m13e_04_rogue_signature_refused_by_the_node(system):
    r = system.update(1, "rogue_slotA.tsn", "node_slotB.tsn", UPDATE_TIMEOUT)
    # downloaded in full and refused by the node's own check, not earlier
    # (round 7 "passed" on an erase refused for another reason)
    assert r["state"] == "FAILED" and "0xFF01" in r.get("why", ""), r
    assert r["blocks_sent"] == r["blocks_total"] > 0, r
    st = system.wait_node(1, lambda x: not x["updating"], timeout=600)
    assert st["slot"] == "B", st
    fd00 = uds_read(VCAN, 1, [0xFD00])[0xFD00]
    assert fd00[2] == 1 and fd00[4] == 0xA5, fd00.hex()     # still B, still confirmed
    assert fd00[20:24] == (2).to_bytes(4, "big"), fd00.hex()  # floor not raised to 3


def test_m13e_05_node_reset_during_download(system):
    if not system.can_reset():
        pytest.skip("pending: repo 3's tools/renode/node_vcan.py has no node reset hook yet")
    start = system.node(1)
    assert start["slot"] == "B" and not start["updating"], start
    # Scenario 04 ended with the gateway's abort reset; behind an emulated
    # bootloader the node takes longer to answer UDS again than NODE_STATUS
    # suggests (round 15 started too early: "no response in READ_MODE").
    fd00 = uds_read(VCAN, 1, [0xFD00], attempts=10)[0xFD00]
    assert fd00[0] == 0 and fd00[2] == 1, fd00.hex()      # application, on slot B
    out, rc = system.gw.run("gwctl update --node 1 /data/m13/good3_slotA.tsn /data/m13/node_slotB.tsn")
    assert rc == 0, out
    # reset the node part-way through TransferData
    end = time.time() + UPDATE_TIMEOUT
    while time.time() < end:
        p = system.gw.json("gwctl progress --node 1")
        if p.get("blocks_sent", 0) >= 4 or p.get("state") in ("DONE", "FAILED", "REJECTED"):
            break
        time.sleep(5)
    assert p.get("state") not in ("DONE", "FAILED", "REJECTED"), p
    lines_before = len(system.gw.ok("journalctl -b -t gatewayd -o cat --no-pager").splitlines())
    other = [n for n in system.node_numbers if n != 1]
    frames_before = {n: system.node(n)["frames"] for n in other}
    system.reset_node(1)
    end = time.time() + UPDATE_TIMEOUT
    while time.time() < end:
        p = system.gw.json("gwctl progress --node 1")
        if p.get("state") in ("DONE", "FAILED", "REJECTED"):
            break
        time.sleep(10)
    after = system.gw.ok("journalctl -b -t gatewayd -o cat --no-pager").splitlines()[lines_before:]
    # The reset half (it must pass): the reset node keeps its flash and comes
    # back on its confirmed slot, and the other nodes never reset
    for n in other:
        x = system.node(n)
        assert x["live"] == "online" and x["frames"] > frames_before[n], x
    if p.get("state") == "DONE":
        # Recovered in place (repo 2 uds-contract.md step 7): the node came
        # back in its default session, the retried block met NRC 0x7F, and
        # the gateway sent 10 02 and erased again
        assert p["result"] == "success", p
        assert any("lost the programming session" in l for l in after), after
    else:
        # Or the restarts ran out: the update fails, the bootloader still
        # names slot B and the node comes back on it, confirmed ...
        assert p.get("state") == "FAILED", p
        system.wait_node(1, lambda x: x["live"] == "online" and x["slot"] == "B" and not x["updating"],
                         timeout=900)
        fd00 = uds_read(VCAN, 1, [0xFD00], attempts=10)[0xFD00]
        assert fd00[2] == 1 and fd00[4] == 0xA5, fd00.hex()
        # ... and the same update is sent again. Over host vcan, Renode's
        # SocketCAN bridge can burst frames into the node's 3-deep bxCAN RX
        # FIFO after a launcher reset, the node drops a consecutive frame
        # and the gateway's socket reports ECOMM: repo 3's E14, an emulator
        # limit accepted by the coordinator; the sustained download after a
        # reset belongs to hardware (T-HIL-04 to T-HIL-06).
        r = system.update(1, "good3_slotA.tsn", "node_slotB.tsn", UPDATE_TIMEOUT)
        if r["state"] != "DONE" and "ECOMM" in r.get("why", ""):
            pytest.xfail("repo 3 E14: frames lost into the emulated bxCAN over the vcan "
                         "bridge after a reset (%s); the reset half passed" % r["why"])
        assert r["state"] == "DONE" and r["result"] == "success", r
    system.wait_node(1, lambda x: x["slot"] == "A" and not x["updating"], timeout=600)
    fd00 = uds_read(VCAN, 1, [0xFD00])[0xFD00]
    assert fd00[2] == 0 and fd00[20:24] == (3).to_bytes(4, "big"), fd00.hex()
