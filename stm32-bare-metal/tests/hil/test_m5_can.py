# SPDX-License-Identifier: Apache-2.0
"""Milestone M5 hardware tests: bxCAN on a real bus.

Spec 7.4 and 8a M5 Mh: HIL-CAN-01 to HIL-CAN-04.

Bus for every test here (spec 4.4): SN65HVD230 on each node, D to PD1
(CAN1_TX), R to PD0 (CAN1_RX), Rs to GND (high-speed mode), 3V3 and GND from
the board; CANH and CANL as a twisted pair between the two transceivers; a
120 ohm terminator at each end (about 60 ohm measured across CANH-CANL with
power off, recorded in the log). 500 kbit/s, BTR 0x001A0005, sample point
85.7 percent.
"""
import struct
import threading
import time

import pytest

from benchlib import CAN_STATES

pytestmark = [pytest.mark.hil]

STATE = {name: i for i, name in enumerate(CAN_STATES)}
FRAME_BITS = 95  # standard ID, DLC 4, worst-case stuffing, plus 3 bits IFS


def _bus_ohms(operator, rec):
    v = operator.ask("Ohms across CANH-CANL with both nodes powered off (about 60 expected)")
    rec("bus_resistance", v, "ohm")


@pytest.mark.can2
def test_hil_can_01_silent_loopback_then_external_loopback(board, can_peer, rec):
    """HIL-CAN-01: silent-loopback self-test, then frames through the bus.

    Requirements: BM-CAN-01, BM-CAN-06, BM-CAN-10.

    Bench setup:
        Two nodes on the bus described at the top of this file; the second
        node (BM_PORT_PEER) runs the same test_agent image.

    Procedure:
        1. TEST_RUN can_selftest on the node: silent loopback (LBKM = 1,
           SILM = 1, no transceiver traffic) through four filter banks:
           0x123 standard data, 0x1ABCDE5 extended data, 0x2AA standard
           remote, 0x777 extended remote. Reply: frames matched and the filter
           match index of each.
        2. The node re-initialises in normal mode with its default filters
           (bank 0: all standard frames to FIFO 0; bank 1: all extended
           frames to FIFO 1). Same on the peer.
        3. Node sends standard 0x321 and extended 0x18DAF110 with 8 data bytes;
           the peer polls CAN_EVENT. Then the reverse direction.

    Expected values:
        Self-test 4 of 4, indices [0, 0, 1, 1] (FMI counts per FIFO: bank 0
        and bank 2 are FIFO 0 filters 0 and 1; banks 1 and 3 are FIFO 1
        filters 0 and 1). External: each frame received once, data intact,
        standard frames with FMI 0 from FIFO 0, extended with FMI 0 from
        FIFO 1.

    Pass criterion (spec 7.4): all frames received with the right filter
    index.
    """
    _st, body = board.tr("can_selftest", timeout=3.0)
    rec("selftest_matched", body[0], fmi=list(body[1:5]))
    assert body[0] == 4 and list(body[1:5]) == [0, 0, 1, 1]
    can_peer.can_poll()
    board.can_poll()
    for tx, rx in ((board, can_peer), (can_peer, board)):
        frames = [(0x321, False, bytes(range(8))), (0x18DAF110, True, bytes(range(10, 18)))]
        for cid, ext, data in frames:
            st, _ = tx.can_send(cid, data, ext=ext)
            assert st == 0
        time.sleep(0.05)
        got = rx.can_poll()
        rec(f"{tx.name}_to_{rx.name}", [(hex(g[0]), g[1], g[4]) for g in got])
        assert len(got) == 2
        for (cid, ext, data), g in zip(frames, got):
            assert g[0] == cid and g[1] == ext and g[5] == data and g[4] == 0


def _load_run(node, can_id, seconds, gap_us, results):
    sent = 0
    t_end = time.monotonic() + seconds
    while time.monotonic() < t_end:
        n = min(65535, max(1, int((t_end - time.monotonic()) * 1e6 / (gap_us + 5))))
        _st, b = node.tr("can_send_many", struct.pack("<IHH", can_id, n, gap_us), timeout=n * 0.002 + 10)
        sent += struct.unpack("<I", b[:4])[0]
    results[node.name] = sent


def _exchange(board, can_peer, seconds, gap_us, rec, tag):
    s0 = {b.name: b.stats_named()["can"] for b in (board, can_peer)}
    results = {}
    threads = [threading.Thread(target=_load_run, args=(board, 0x180, seconds, gap_us, results)),
               threading.Thread(target=_load_run, args=(can_peer, 0x181, seconds, gap_us, results))]
    t0 = time.monotonic()
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    dt = time.monotonic() - t0
    time.sleep(0.2)
    s1 = {b.name: b.stats_named()["can"] for b in (board, can_peer)}
    d = {n: {k: s1[n][k] - s0[n][k] for k in s1[n] if k not in ("tec", "rec", "state")} for n in s1}
    total = results["node"] + results["peer"]
    load = total * FRAME_BITS / (dt * 500_000)
    rec(f"{tag}_frames_sent", results)
    rec(f"{tag}_bus_load", round(load * 100, 1), "%", seconds=round(dt))
    rec(f"{tag}_deltas", d)
    rec(f"{tag}_end_state", {n: (s1[n]["tec"], s1[n]["rec"], CAN_STATES[s1[n]["state"]]) for n in s1})
    return results, d, s1, load


@pytest.mark.can2
def test_hil_can_02_two_nodes_80_percent_load_10_min(board, can_peer, operator, rec):
    """HIL-CAN-02: two-node 500 kbit/s exchange at 80 percent load, 10 minutes.

    Requirements: BM-CAN-04, BM-CAN-08.

    Bench setup:
        Two nodes, terminated bus. Optional: the analyzer on PD1/PD0 to
        confirm the load (LA-CAN-01 wiring).

    Procedure:
        1. Record the bus resistance (power off) once.
        2. STATS can on both nodes.
        3. Both nodes run TEST_RUN can_send_many in parallel for 600 s:
           node ID 0x180, peer ID 0x181, DLC 4 with a counter payload, a
           475 us gap between queued frames. With about 95 bits per frame at
           500 kbit/s (190 us on the wire), two senders at one frame per
           475 us each give 2 x 190 / 475 = 80 percent load. Adjust
           BM_CAN_GAP_US if the computed load recorded in the log is off.
        4. STATS can on both nodes again.

    Expected values:
        Frames sent by one node == frames received (FIFO 0) by the other;
        FIFO overrun (FOVR) delta 0 on both; TEC and REC 0, error active.
        TXFP = 1 keeps the transmit order chronological.

    Pass criterion (spec 7.4): no lost frames, FOVR 0.
    """
    import os

    _bus_ohms(operator, rec)
    gap = int(os.environ.get("BM_CAN_GAP_US", "475"))
    sent, d, s1, load = _exchange(board, can_peer, 600, gap, rec, "load")
    assert d["peer"]["rx_fifo0"] == sent["node"], "peer lost frames"
    assert d["node"]["rx_fifo0"] == sent["peer"], "node lost frames"
    assert d["node"]["fifo_overruns"] == 0 and d["peer"]["fifo_overruns"] == 0
    assert load >= 0.6, "bus load far below the 80 percent target: lower BM_CAN_GAP_US"


def test_hil_can_03_lone_node_error_passive_not_bus_off(board, operator, rec):
    """HIL-CAN-03: a lone node transmitting parks at error passive.

    Requirements: BM-CAN-09.

    Bench setup:
        Node with its transceiver and one 120 ohm terminator; the second node
        unplugged from the bus (or powered off). With no other node, nobody
        drives the ACK slot.

    Procedure:
        1. Operator disconnects the peer.
        2. CAN_SEND one standard frame; NART = 0 retransmits it forever.
        3. Poll STATS can every 100 ms for 3 s: TEC, REC, state, bus-off
           count.

    Expected values:
        Each ACK error adds 8 to TEC; after 16 attempts TEC reaches 128 and
        the node is error passive. In error passive an ACK error with no
        dominant bit seen does not increase TEC further (ISO 11898-1 fault
        confinement), so TEC stays at 128: no bus-off.

    Pass criterion (spec 7.4): TEC rises to 128 and stops, state error
    passive, no bus-off.
    """
    operator.do("Disconnect the second node from CANH/CANL (leave this node's terminator fitted).")
    s0 = board.stats_named()["can"]
    st, _ = board.can_send(0x123, b"\x01\x02\x03\x04")
    assert st == 0
    history = []
    for _ in range(30):
        time.sleep(0.1)
        c = board.stats_named()["can"]
        history.append((c["tec"], CAN_STATES[c["state"]]))
    rec("tec_history", history)
    c = board.stats_named()["can"]
    assert c["tec"] == 128
    assert c["state"] == STATE["ERROR_PASSIVE"]
    assert c["to_bus_off"] == s0["to_bus_off"]
    operator.do("Reconnect the second node to the bus.")


@pytest.mark.can2
def test_hil_can_04_counters_and_state_consistent(board, can_peer, operator, rec):
    """HIL-CAN-04: STATS counters and error state during CAN-02 and CAN-03.

    Requirements: BM-CAN-11.

    Bench setup:
        Two nodes, terminated bus; the operator unplugs and replugs the peer.

    Procedure:
        1. Run the HIL-CAN-02 exchange for 30 s; check counters agree between
           the nodes (sent == received, TEC/REC 0, state error active).
        2. Unplug the peer; node sends one frame; after 2 s: TEC 128, error
           passive, tx_errors increased, to_bus_off unchanged.
        3. Replug the peer; the pending frame is acknowledged; send 200 more
           frames; TEC decreases by 1 per successful frame, so it is back
           under 96 (error active, below the warning limit) and the node
           reports error active again.
        4. Check every counter only moved in the expected direction and by
           amounts consistent with the bus events.

    Expected values:
        As in each step; recoveries 0 (no bus-off happened).

    Pass criterion (spec 7.4): values consistent with bus events.
    """
    sent, d, s1, _load = _exchange(board, can_peer, 30, 475, rec, "short")
    assert d["peer"]["rx_fifo0"] == sent["node"] and d["node"]["rx_fifo0"] == sent["peer"]
    assert d["node"]["tx_frames"] == sent["node"] and d["peer"]["tx_frames"] == sent["peer"]
    for n in s1:
        assert s1[n]["tec"] == 0 and s1[n]["rec"] == 0 and s1[n]["state"] == STATE["ERROR_ACTIVE"]

    operator.do("Unplug the second node from CANH/CANL.")
    a = board.stats_named()["can"]
    board.can_send(0x123, b"\xAA")
    time.sleep(2.0)
    b = board.stats_named()["can"]
    rec("lone", {"tec": b["tec"], "state": CAN_STATES[b["state"]], "tx_errors": b["tx_errors"] - a["tx_errors"]})
    assert b["tec"] == 128 and b["state"] == STATE["ERROR_PASSIVE"]
    assert b["tx_errors"] > a["tx_errors"] and b["to_bus_off"] == a["to_bus_off"]

    operator.do("Plug the second node back in.")
    time.sleep(0.5)
    board.tr("can_send_many", struct.pack("<IHH", 0x180, 200, 500), timeout=5.0)
    time.sleep(0.2)
    c = board.stats_named()["can"]
    rec("after_replug", {"tec": c["tec"], "state": CAN_STATES[c["state"]], "recoveries": c["recoveries"]})
    assert c["tec"] < 96 and c["state"] == STATE["ERROR_ACTIVE"]
    assert c["recoveries"] == a["recoveries"]
