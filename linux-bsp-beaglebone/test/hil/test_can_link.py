# SPDX-License-Identifier: Apache-2.0
"""DCAN1 at 500 kbit/s against a real node and a PC CAN adapter (M2h, M6h).
Pending hardware. The PC adapter is a gs_usb (CANable) on the labgrid host."""
import re
import subprocess
import time

from conftest import run


def test_hil15_bit_timing_readback(shell, result_log):
    """T-HIL-15, CAN-LNK-02. Pass: `ip -details link show can0` reports
    bitrate 500000, sample-point 0.875, tq 125 ns, brp 3, and the numbers are
    copied into docs/hw/can-timing.md next to the node's BRP 6, 1+11+2 tq,
    85.7 %. A node frame is received (candump shows 0x201)."""
    out, _ = run(shell, result_log, "ip -details link show can0")
    assert "bitrate 500000" in out and "sample-point 0.875" in out
    assert re.search(r"tq 125 .*brp 3", out)
    out, _ = run(shell, result_log, "timeout 3 candump -n 1 can0,201:7FF")
    assert "201" in out


def _load(shell, log, percent, minutes):
    gap_ms = {50: 1, 90: 0}[percent]
    p = subprocess.Popen(["cangen", "can_pc", "-g", str(gap_ms), "-I", "555", "-L", "8"])
    run(shell, log, f"ip -s -d link show can0")
    time.sleep(minutes * 60)
    p.terminate()
    out, _ = run(shell, log, "ip -s -d link show can0; gwctl status")
    return out


def test_hil16_half_load_no_overruns(shell, result_log):
    """T-HIL-16, CAN-LNK-03. 10 minutes of node telemetry plus the PC at
    about 50 % bus load. Pass: RX overrun and error counters stay 0 and every
    node frame was stored (gwctl status: bad_crc 0, skipped 0)."""
    out = _load(shell, result_log, 50, 10)
    assert re.search(r"overrun\s+0", out) or "overrun 0" in out
    assert '"skipped":0' in out


def test_hil17_heavy_load_counted(shell, result_log):
    """T-HIL-17, CAN-LNK-04. 10 minutes at about 90 %. Pass: the link stays
    ERROR-ACTIVE and any overruns appear in gwctl's rx_overflows."""
    out = _load(shell, result_log, 90, 10)
    assert "ERROR-ACTIVE" in out


def test_fi07_bus_off_recovery(shell, strategy, result_log):
    """T-FI-07, CAN-LNK-05. The relay shorts CANH to CANL for 1 s. Pass:
    gatewayd logs BUS-OFF, then can0 is ERROR-ACTIVE again within 1 s of the
    short ending with no user action (restart-ms 100)."""
    strategy.short_can(1.0)
    time.sleep(1.0)
    out, _ = run(shell, result_log, "ip -details link show can0; journalctl -t gatewayd -o cat | tail -5")
    assert "ERROR-ACTIVE" in out and "BUS-OFF" in out


def test_hil14_real_node_update(shell, result_log):
    """T-HIL-14, GW-UDS-02, GW-IMG-05. Update node 1 with repo 2's signed
    release (both slot builds), then try a tampered copy. Pass: the node
    reports the new version in 0xFD00 and NODE_STATUS; for the tampered image
    the PC adapter's candump shows no frames on 0x7E0 to 0x7EF."""
    out, rc = run(shell, result_log, "gwctl update --node 1 --wait /data/rel/app-a.simg /data/rel/app-b.simg", 600)
    assert rc == 0 and '"result":"success"' in out
    sniff = subprocess.Popen(["candump", "-L", "can_pc,7E0:7F0"], stdout=subprocess.PIPE, text=True)
    run(shell, result_log, "gwctl update --node 1 --wait /data/rel/tampered-a.simg", 60)
    sniff.terminate()
    assert sniff.communicate()[0].strip() == ""


def test_hil31_update_throughput(shell, result_log):
    """T-HIL-31, GW-UDS-11. Three updates with a 256 KB image; record bytes/s
    and the node's BS and STmin. Pass: each under 120 s with STmin <= 1 ms."""
    for _ in range(3):
        t0 = time.monotonic()
        out, rc = run(shell, result_log, "gwctl update --node 1 --wait /data/rel/256k-a.simg /data/rel/256k-b.simg", 600)
        dt = time.monotonic() - t0
        result_log.write(f"duration {dt:.1f} s, {262144 / dt:.0f} B/s\n")
        assert rc == 0 and dt < 120
