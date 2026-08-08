# SPDX-License-Identifier: Apache-2.0
"""The HIL tests only call strategy methods that exist, bench parts that are
missing make a test skip as pending hardware instead of erroring, and the
logic analyzer analysis measures what T-HIL-24 needs."""
import pathlib
import re
import sys

import pytest

HIL = pathlib.Path(__file__).resolve().parents[1] / "hil"
pytest.importorskip("labgrid")
sys.path.insert(0, str(HIL / "labgrid"))
import gatewaybench  # noqa: E402
from gatewaystrategy import GatewayStrategy  # noqa: E402


def test_every_called_strategy_method_exists():
    called = set()
    for f in HIL.glob("*.py"):
        called |= set(re.findall(r"\bstrategy\.([a-z_]\w*)\(", f.read_text()))
    assert called, "no strategy calls found"
    missing = sorted(m for m in called if not callable(getattr(GatewayStrategy, m, None)))
    assert not missing, missing


def test_bench_yaml_declares_the_sd_mux_by_name():
    text = (HIL / "labgrid/bench.yaml").read_text()
    assert re.search(r"USBSDWireDriver:\s*\n\s+name: sdmux", text)


class _NoTarget:
    def get_driver(self, cls, name=None, **kw):
        raise LookupError(f"no {cls} named {name}")


class _Bench(gatewaybench.GatewayBenchMixin):
    target = _NoTarget()


@pytest.mark.parametrize("call", [
    lambda b: b.press_button(0.1),
    lambda b: b.short_can(0.1),
    lambda b: b.reset_node(1),
    lambda b: b.light("dark"),
    lambda b: b.capture_la("P8.11", 1),
    lambda b: b.boot_from("emmc"),
    lambda b: b.set_ethernet_link(False),
])
def test_missing_bench_part_skips_as_pending_hardware(call):
    with pytest.raises(pytest.skip.Exception, match="pending hardware"):
        call(_Bench())


def square(freq, duty, seconds, rate=10000, channel="D1"):
    rows, period = [], 1.0 / freq
    for i in range(int(seconds * rate)):
        t = i / rate
        rows.append({"time": f"{t:.6f}", channel: "1" if (t % period) < duty * period else "0"})
    return rows


def test_la_capture_frequency_and_duty():
    cap = gatewaybench.LaCapture(square(4.0, 0.5, 3.0), "D1")
    assert abs(cap.frequency() - 4.0) < 0.01
    assert abs(cap.duty() - 0.5) < 0.01


def test_la_capture_heartbeat_pulses():
    # 100 on, 100 off, 100 on, 700 off
    rows, rate = [], 10000
    pattern = [(0.1, 1), (0.1, 0), (0.1, 1), (0.7, 0)]
    t = 0.0
    for _ in range(4):
        for length, level in pattern:
            for _ in range(int(length * rate)):
                rows.append({"time": f"{t:.6f}", "D1": str(level)})
                t += 1.0 / rate
    cap = gatewaybench.LaCapture(rows, "D1")
    assert all(abs(h - 0.1) < 0.001 for h in cap.highs())
    lows = cap.lows()
    assert any(abs(x - 0.1) < 0.001 for x in lows) and any(abs(x - 0.7) < 0.001 for x in lows)
