"""T-HOST-14 (Python side) and FW-CAN-02: the generated module, the DBC and the
golden vectors agree; repo 4 can copy these checks.
@verifies FW-CAN-02 FW-CAN-03 FW-CAN-05
"""
import os
import sys

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "candefs"))

import node_defs as nd  # noqa: E402


def test_crc_catalogue():
    assert nd.crc8(b"123456789") == 0x4B == nd.CRC8_CHECK


def test_golden_vectors_roundtrip():
    for name, fid, raw, data in nd.GOLDEN:
        u = nd.unpack(fid, data)
        assert u["name"] == name and u["crc_ok"]
        f = nd.FRAMES[name]
        phys = {}
        for s in f["signals"]:
            phys[s["name"]] = raw[s["name"]] * s["scale"] + s["offset"]
        fid2, data2 = nd.pack(name, u["node"], u["counter"], u["status"], **phys)
        assert (fid2, data2) == (fid, data)


def test_ids_and_uds():
    assert nd.frame_id("NODE_STATUS", 1) == 0x201
    assert nd.frame_id("GW_HEARTBEAT") == 0x010
    assert nd.uds_ids(1) == (0x7E0, 0x7E8)
    assert nd.uds_ids(8) == (0x7E7, 0x7EF)
    assert nd.identify(0x288) == ("TIMING_STATS", 8)
    assert nd.identify(0x7DF) is None
    with pytest.raises(ValueError):
        nd.frame_id("ENV", 9)


def test_not_available_and_status():
    fid, data = nd.pack("ACC_SUMMARY", 4, counter=7, status=0x3, ax=-981, ay=None)
    u = nd.unpack(fid, data)
    assert u["signals"] == {"ax": -981, "ay": None, "az": None}
    assert u["status_bits"] == {"acc_degraded": True, "acc_overrun": True}
    assert u["counter"] == 7


def test_corruption_detected():
    fid, data = nd.pack("ENV", 2, temperature=21.5)
    bad = bytearray(data)
    bad[0] ^= 1
    assert not nd.unpack(fid, bytes(bad))["crc_ok"]
    assert not nd.unpack(fid + 1, data)["crc_ok"]


def test_counter_check():
    c = nd.CounterCheck()
    assert c.check(0x201, 14) == "first"
    assert c.check(0x201, 15) == "ok"
    assert c.check(0x201, 0) == "ok"
    assert c.check(0x201, 0) == "repeated"
    assert c.check(0x201, 3) == "lost 2"


def test_dbc_matches_module():
    cantools = pytest.importorskip("cantools")
    db = cantools.database.load_file(os.path.join(ROOT, "docs", "can", "node.dbc"))
    assert len(db.messages) == 1 + 6 * 8
    for name, fid, raw, data in nd.GOLDEN:
        m = db.get_message_by_frame_id(fid)
        d = m.decode(data, decode_choices=False, scaling=False)
        for k, v in raw.items():
            assert d[k] == v
        assert d["e2e_crc"] == data[7]
