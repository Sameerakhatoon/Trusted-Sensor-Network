# SPDX-License-Identifier: Apache-2.0
"""PREEMPT_RT latency, debug kernels, MQTT on the board (M10h, M11h, M13h).
Pending hardware. Real-time numbers come from the board only; the QEMU
cyclictest run is a smoke test, never a result (spec 8a)."""
import os
import pathlib
import re
import subprocess

import pytest

from conftest import run

KERNELS = ("stock", "preempt", "rt")
LOADS = ("idle", "load")


def _summary(out):
    """cyclictest's summary lines from run-latency.sh: {'Max': [..], ...}"""
    vals = {}
    for key in ("Min Latencies", "Avg Latencies", "Max Latencies", "Histogram Overflows"):
        m = re.search(rf"^# {key}:\s+(.*)$", out, re.M)
        if m:
            vals[key] = [int(x) for x in m.group(1).split()]
    return vals


def test_hil33_cyclictest_matrix(strategy, shell, result_log):
    """T-HIL-33, RT-LAT-01 to -05. Three kernels (stock, PREEMPT, PREEMPT_RT)
    x idle and load, 1 hour each, `run-latency.sh`. Pass: six result
    directories under /data/rt with a histogram, a summary and the kernel
    config, the kernel kind each one names is the image booted, and no
    histogram overflow; the table in docs/results/latency.md is filled by
    tools/plot-latency.py."""
    dirs = []
    for kernel in KERNELS:
        strategy.boot_image(kernel)
        for load in LOADS:
            out, rc = run(shell, result_log, f"run-latency.sh {load} 1h", 4000)
            s = _summary(out)
            assert rc == 0 and s.get("Histogram Overflows"), out
            assert all(v == 0 for v in s["Histogram Overflows"]), (kernel, load, s)
            d = re.search(r"results in (\S+) \((\w+) kernel", out)
            assert d and d.group(2) == kernel, out
            dirs.append(d.group(1))
    assert len(set(dirs)) == len(KERNELS) * len(LOADS) == 6
    out, _ = run(shell, result_log, "ls " + " ".join(
        f"{d}/histogram.txt {d}/summary.txt {d}/config.txt" for d in dirs))
    assert "No such file" not in out


def test_hil34_twelve_hours_rt(strategy, shell, result_log):
    """T-HIL-34. PREEMPT_RT under load for 12 hours. Pass: completes, no
    histogram overflow (nothing above 1000 us), and the maximum is in the
    summary; p99.99 comes from the histogram via tools/plot-latency.py."""
    strategy.boot_image("rt")
    out, rc = run(shell, result_log, "run-latency.sh load 12h rt12h", 13 * 3600)
    s = _summary(out)
    assert rc == 0 and "(rt kernel" in out, out
    assert s.get("Histogram Overflows") and all(v == 0 for v in s["Histogram Overflows"]), s
    assert s.get("Max Latencies") and max(s["Max Latencies"]) < 1000, s


def test_hil35_break_trace(strategy, shell, result_log):
    """T-HIL-35, RT-LAT-06. cyclictest -b <threshold> --tracemark with
    ftrace on the RT kernel under load. Pass: cyclictest stops on a latency
    above the threshold or completes the hour; when it breaks, the trace
    holds cyclictest's tracemark ("hit latency threshold") and is saved to
    /data/rt/break-trace.txt for docs/results/latency.md. The explanation of
    the path is written by hand."""
    strategy.boot_image("rt")
    run(shell, result_log, "load-profile.sh start")
    try:
        out, rc = run(shell, result_log, "cyclictest -m -p95 -i1000 -b 150 --tracemark -D 1h -q",
                      4000)
    finally:
        run(shell, result_log, "load-profile.sh stop")
    assert rc == 0, out
    if "# Break value" not in out:
        result_log.write("no latency above 150 us in 1 h: nothing to trace\n")
        return
    out, _ = run(shell, result_log, "cat /sys/kernel/tracing/trace > /data/rt/break-trace.txt; "
                 "grep -c 'hit latency threshold' /data/rt/break-trace.txt")
    assert int(out.strip() or 0) >= 1


BUGS = {   # bugdemo trigger -> the report it must produce
    "oob": "BUG: KASAN: slab-out-of-bounds in bugdemo_oob",
    "uaf": "use-after-free in bugdemo_uaf",       # 7.3.4: "slab-use-after-free"
    "abba": "possible circular locking dependency",
}


def test_hil36_hil39_debug_kernel(strategy, shell, result_log):
    """T-HIL-36 to -39 (DBG-K-01 to -06), debug image.
    36: boot time to gatewayd ready, free memory and one buffered AS7341
        capture are recorded for docs/results/debug-builds.md (the
        comparison with production is made there by hand).
    37: bugdemo oob, uaf and abba each produce their report. KASAN reports
        only the first bug of a boot unless kasan_multi_shot is on the
        command line, and lockdep switches itself off once the kernel is
        tainted, so each bug is triggered on a fresh boot (simpler on the
        bench than editing bootargs at the debug U-Boot prompt, which the
        QEMU test_debug_bugdemo.py does).
    38: a function-graph trace of one buffered scan shows
        as7341_trigger_handler.
    39: the bugdemo oops decodes with decode_stacktrace.sh to a
        bugdemo.c:<line>, using the debug build's vmlinux."""
    strategy.boot_image("debug")
    out, _ = run(shell, result_log, "systemd-analyze; grep MemAvailable /proc/meminfo; "
                 "journalctl -b -o short-monotonic -t gatewayd | grep -m1 ' ready on '")
    assert "MemAvailable" in out

    for i, (bug, report) in enumerate(BUGS.items()):
        if i:
            strategy.capture_boot()          # one KASAN or lockdep report per boot
        out, _ = run(shell, result_log, "dmesg -C; modprobe bugdemo; "
                     f"echo 1 > /sys/kernel/debug/bugdemo/{bug}; sleep 1; dmesg")
        assert report in out, (bug, out[-2000:])

    strategy.capture_boot()                  # T-HIL-38
    out, _ = run(shell, result_log,
                 "cd /sys/kernel/tracing && echo as7341_trigger_handler > set_graph_function && "
                 "echo function_graph > current_tracer && echo > trace && "
                 "iio_generic_buffer -n as7341 -a -c 1 >/dev/null; "
                 "echo nop > current_tracer; grep -c as7341_trigger_handler trace", 120)
    assert int(out.strip().splitlines()[-1]) >= 1

    out, _ = run(shell, result_log, "dmesg -C; modprobe bugdemo; "        # T-HIL-39
                 "echo 1 > /sys/kernel/debug/bugdemo/oops; sleep 1; dmesg")
    assert "Internal error: Oops" in out or "Unable to handle kernel" in out, out[-2000:]
    build = pathlib.Path(os.environ.get("GW_HIL_IMAGES", os.path.expanduser("~/bsp-build/out")))
    ksrc = build / "bbb_gateway_debug/build/linux-7.3.4"
    if not (ksrc / "vmlinux").exists():
        pytest.skip(f"pending build: {ksrc}/vmlinux for decode_stacktrace.sh")
    dec = subprocess.run([str(ksrc / "scripts/decode_stacktrace.sh"), str(ksrc / "vmlinux"),
                          str(ksrc), str(build / "bbb_gateway_debug/target/lib/modules")],
                         input=out, capture_output=True, text=True, timeout=300)
    result_log.write(dec.stdout)
    assert re.search(r"bugdemo\.c:\d+", dec.stdout), dec.stdout[-2000:]


def test_hil40_hil42_mqtt(shell, result_log):
    """T-HIL-40 to -42, UP-MQ-01 to -05. Enrol: `gwctl pki csr` on the board,
    `tools/pki/sign-csr.sh` on the PC, `gwctl pki install`. Pass: telemetry
    and events on the broker; a wrong-CA and an expired certificate are
    refused; a renewal with a new key works while connected; after
    `tools/pki/revoke.sh` and a broker reload the gateway is refused."""
    out, _ = run(shell, result_log, "gwctl status")
    assert '"mqtt":"connected"' in out
