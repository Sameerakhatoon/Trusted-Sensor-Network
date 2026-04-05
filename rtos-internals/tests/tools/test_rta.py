"""T-HOST-10: rta.py on textbook sets, the lab's set B, DM assignment,
blocking and jitter terms, the CAN frame time; T-SA-05 gate on the real
task set.
@verifies TA-RTA-03 TA-RTA-05 FW-ARC-01 FW-ARC-02 FW-CAN-08
"""
import math
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "rta"))

import rta  # noqa: E402


def t(name, c, tt, d=None, j=0):
    return {"name": name, "c_us": c, "t_us": tt, "d_us": d or tt, "j_us": j}


def test_ll_bound_values():
    assert rta.ll_bound(1) == 1.0
    assert abs(rta.ll_bound(2) - 0.8284) < 1e-4
    assert abs(rta.ll_bound(3) - 0.7798) < 1e-4
    assert abs(rta.ll_bound(1000) - math.log(2)) < 1e-3


def test_rta_textbook_set():
    # Classic three-task example (Burns and Wellings): C/T = 3/7, 3/12, 5/20
    a, b, c = t("a", 3, 7), t("b", 3, 12), t("c", 5, 20)
    assert rta.response_time(a, [], [])[0] == 3
    assert rta.response_time(b, [a], [])[0] == 6
    assert rta.response_time(c, [a, b], [])[0] == 20


def test_set_b_fails_bound_passes_rta():
    ts = [t("a", 2, 10), t("b", 6, 30), t("c", 18, 40, 40)]
    u = sum(x["c_us"] / x["t_us"] for x in ts)
    assert abs(u - 0.85) < 1e-9 and u > rta.ll_bound(3)
    order = rta.dm_order(ts)
    trace = []
    r, ok = rta.response_time(order[-1], order[:-1], [], trace=trace)
    assert ok and r == 30 and r <= 40
    assert trace[-1] == trace[-2]  # converged


def test_dm_order_and_pin():
    ts = [t("slow", 1, 100, 100), t("tight", 1, 100, 5), t("sup", 1, 250, 50)]
    ts[2]["pin_top"] = True
    assert [x["name"] for x in rta.dm_order(ts)] == ["sup", "tight", "slow"]


def test_blocking_and_jitter_terms():
    hi = t("hi", 2, 10, j=3)
    lo = t("lo", 4, 50)
    r0, _ = rta.response_time(lo, [hi], [])
    rb, _ = rta.response_time(lo, [hi], [], blocking=5)
    assert r0 == 6 and rb == 13  # 4 + 5 + ceil((13 + 3) / 10) * 2 = 13
    isr = [{"tmin_us": 1, "c_us": 0.1}]
    ri, ok = rta.response_time(lo, [], isr)
    assert ok and abs(ri - 4.5) < 0.2


def test_miss_detected():
    hi = t("hi", 6, 10)
    lo = t("lo", 5, 12, 12)
    r, ok = rta.response_time(lo, [hi], [])
    assert not ok and r > 12


def test_can_frame_time():
    assert round(rta.can_frame_us(500000)) == 270  # 135 bits with worst stuffing
    rows = rta.can_rta([{"name": "a", "id": 1, "t_us": 1000, "j_us": 0},
                        {"name": "b", "id": 2, "t_us": 1000, "j_us": 0}], 500000)
    assert abs(rows[0]["r_us"] - 540) < 1  # blocked by one frame, then its own
    assert rows[1]["r_us"] >= rows[0]["r_us"]


def test_gate_on_real_taskset():
    out = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "rta", "rta.py"), "--check"],
                         capture_output=True, text=True)
    assert out.returncode == 0, out.stdout + out.stderr
    assert "schedulable" in out.stdout
