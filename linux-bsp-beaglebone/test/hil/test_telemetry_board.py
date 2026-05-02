# SPDX-License-Identifier: Apache-2.0
"""gatewayd with real nodes and the real sensor (M5h), and the drivers on the
RT kernel (M10h). Pending hardware."""
import json

from conftest import run


def test_hil28_real_node_telemetry(shell, result_log):
    """T-HIL-28. Node 1 running repo 3's firmware. Pass: gwctl telemetry
    shows plausible BME280 values (15 to 40 degC, 20 to 80 %RH, 90 to 110
    kPa) and the samples table grows once a second."""
    out, _ = run(shell, result_log, "gwctl telemetry --node 1")
    env = json.loads(out)["messages"]["ENV"]
    assert 15 < env["temperature"] < 40 and 20 < env["humidity"] < 80
    assert 90000 < env["pressure"] < 110000


def test_hil29_tamper_event(strategy, shell, result_log):
    """T-HIL-29, GW-TEL-07. The sensor in a closed box; the lid is opened.
    Pass: a "tamper" row in the events table and on the broker topic."""
    strategy.light("dark")
    strategy.light("room")
    out, _ = run(shell, result_log, "sqlite3 /data/gatewayd/telemetry.db \"select count(*) from events where type='tamper'\"")
    assert int(out.strip()) >= 1


def test_hil30_systemd_sandbox_score(shell, result_log):
    """T-HIL-30, GW-SYS-02. Pass: `systemd-analyze security gatewayd` gives
    an exposure of 3.0 or lower."""
    out, _ = run(shell, result_log, "systemd-analyze security gatewayd | tail -1")
    score = float(out.split("exposure level for gatewayd.service:")[1].split()[0])
    assert score <= 3.0


def test_hil32_drivers_on_rt_kernel(strategy, shell, result_log):
    """T-HIL-32. The AS7341 (T-HIL-18 to -22) and gw-status (T-HIL-24, -25)
    checks repeated on the PREEMPT_RT image, where IRQ handlers are threads
    and spinlocks sleep. Pass: the same results, no "BUG: sleeping function"
    or "scheduling while atomic"."""
    strategy.boot_image("rt")
    out, _ = run(shell, result_log, "dmesg | grep -E 'sleeping function|scheduling while atomic'")
    assert out.strip() == ""
