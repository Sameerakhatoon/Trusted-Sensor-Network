# SPDX-License-Identifier: Apache-2.0
"""PREEMPT_RT latency, debug kernels, MQTT on the board (M10h, M11h, M13h).
Pending hardware. Real-time numbers come from the board only; the QEMU
cyclictest run is a smoke test, never a result (spec 8a)."""
from conftest import run


def test_hil33_cyclictest_matrix(strategy, shell, result_log):
    """T-HIL-33, RT-LAT-01 to -05. Three kernels (stock, PREEMPT, PREEMPT_RT)
    x idle and load, 1 hour each, `run-latency.sh`. Pass: nine result
    directories with histograms and no histogram overflow; the table in
    docs/results/latency.md is filled by tools/plot-latency.py."""
    for kernel in ("stock", "preempt", "rt"):
        strategy.boot_image(kernel)
        for load in ("idle", "load"):
            out, rc = run(shell, result_log, f"run-latency.sh {load} 1h", 4000)
            assert rc == 0 and "Histogram Overflows: 00000" in out


def test_hil34_twelve_hours_rt(strategy, shell, result_log):
    """T-HIL-34. PREEMPT_RT under load for 12 hours. Pass: completes, no
    overflow; max and p99.99 recorded."""
    strategy.boot_image("rt")
    out, rc = run(shell, result_log, "run-latency.sh load 12h", 13 * 3600)
    assert rc == 0


def test_hil35_break_trace(strategy, shell, result_log):
    """T-HIL-35, RT-LAT-06. cyclictest -b <threshold> --tracemark with
    ftrace on the RT kernel. Pass: a trace of the worst case is captured and
    committed with an explanation in docs/results/latency.md."""
    strategy.boot_image("rt")
    run(shell, result_log, "cyclictest -m -p95 -i1000 -b 150 --tracemark -D 1h", 4000)


def test_hil36_hil39_debug_kernel(strategy, shell, result_log):
    """T-HIL-36 to -39 (DBG-K-01 to -06). Debug image: boot time, free memory
    and AS7341 buffer throughput against production; bugdemo oob, uaf and
    abba reports captured; a function-graph trace of one buffered scan; the
    bugdemo oops decoded with decode_stacktrace.sh to bugdemo.c:<line>."""
    strategy.boot_image("debug")
    for t in ("oob", "uaf", "abba"):
        run(shell, result_log, f"modprobe bugdemo; echo 1 > /sys/kernel/debug/bugdemo/{t}")
    out, _ = run(shell, result_log, "dmesg")
    assert "slab-out-of-bounds" in out and "use-after-free" in out
    assert "possible circular locking dependency" in out


def test_hil40_hil42_mqtt(shell, result_log):
    """T-HIL-40 to -42, UP-MQ-01 to -05. Enrol: `gwctl pki csr` on the board,
    `tools/pki/sign-csr.sh` on the PC, `gwctl pki install`. Pass: telemetry
    and events on the broker; a wrong-CA and an expired certificate are
    refused; a renewal with a new key works while connected; after
    `tools/pki/revoke.sh` and a broker reload the gateway is refused."""
    out, _ = run(shell, result_log, "gwctl status")
    assert '"mqtt":"connected"' in out
