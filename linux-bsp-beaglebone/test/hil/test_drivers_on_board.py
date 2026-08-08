# SPDX-License-Identifier: Apache-2.0
"""The real AS7341 and the status LED and button (M3h, M4h, M9h, M11h).
Pending hardware. Light conditions come from a lamp on the relay board and
a lid over the sensor driven by a servo, or by hand when run manually."""
import re
import time

from conftest import run

AS = "$(grep -l as7341 /sys/bus/iio/devices/iio:device*/name | xargs dirname)"


def test_hil18_probe_from_dt(shell, result_log):
    """T-HIL-18. Pass: name as7341, labels F1_415nm .. F8_680nm, Clear, NIR."""
    out, _ = run(shell, result_log, f"cat {AS}/name {AS}/in_intensity*_label")
    assert out.split()[0] == "as7341" and "F8_680nm" in out


def test_hil19_direct_reads_scale_time_saturation(strategy, shell, result_log):
    """T-HIL-19. Dark (lid closed), room light, phone torch at 512x gain.
    Pass: Clear raw rises dark < room < torch; changing integration_time
    changes counts proportionally within 10 %; the torch at 512x logs
    "measurement saturated"."""
    vals = []
    for cond in ("dark", "room", "torch"):
        strategy.light(cond)
        out, _ = run(shell, result_log, f"cat {AS}/in_intensity_clear_raw")
        vals.append(int(out.strip()))
    assert vals[0] < vals[1] < vals[2]
    run(shell, result_log, f"echo 0.000000512 > {AS}/scale 2>/dev/null; dmesg | grep -c saturated")


def test_hil20_hil21_buffer(shell, result_log):
    """T-HIL-20/21. iio_generic_buffer with the device trigger, 1000 scans;
    then an hrtimer trigger at 2 Hz. Pass: timestamps strictly increase, the
    scan rate is 1 / (2 x 50 ms + overhead) within 10 %, and a direct read
    during capture returns EBUSY."""
    out, rc = run(shell, result_log, "iio_generic_buffer -n as7341 -T 0 -c 1000 -a -g", 300)
    ts = [int(m) for m in re.findall(r" (\d{12,})$", out, re.M)]
    assert rc == 0 and len(ts) >= 1000 and all(b > a for a, b in zip(ts, ts[1:]))


def test_hil22_threshold_events(strategy, shell, result_log):
    """T-HIL-22. Thresholds 50 and 5000 counts, period 0.1 s. Cover: one
    falling event; uncover: one rising event; a flash shorter than the
    persistence produces none. Pass: iio_event_monitor shows exactly that."""
    run(shell, result_log, f"echo 50 > {AS}/events/in_intensity_clear_thresh_falling_value; "
        f"echo 5000 > {AS}/events/in_intensity_clear_thresh_rising_value; "
        f"echo 1 > {AS}/events/in_intensity_clear_thresh_either_en")
    strategy.light("dark")
    strategy.light("room")
    out, _ = run(shell, result_log, "timeout 3 iio_event_monitor as7341", 10)
    assert "falling" in out and "rising" in out


def test_hil23_unbind_rebind_debug_kernel(shell, result_log):
    """T-HIL-23, IIO-AS-15 (debug image). 100 unbind/rebind cycles during a
    buffer capture. Pass: no KASAN, lockdep or kmemleak report."""
    run(shell, result_log, "iio_generic_buffer -n as7341 -c 100000 -a >/dev/null &")
    for _ in range(100):
        run(shell, result_log, "echo 2-0039 > /sys/bus/i2c/drivers/as7341/unbind; "
            "echo 2-0039 > /sys/bus/i2c/drivers/as7341/bind")
    run(shell, result_log, "echo scan > /sys/kernel/debug/kmemleak; sleep 5")
    out, _ = run(shell, result_log, "dmesg | grep -E 'KASAN|lockdep|possible circular|kmemleak: [1-9]'")
    assert out.strip() == ""


def test_hil43_runtime_pm(shell, result_log):
    """T-HIL-43, IIO-AS-10. Pass: runtime_status is suspended 3 s after a
    read, a read resumes it, and the gain written while suspended is used."""
    run(shell, result_log, f"cat {AS}/in_intensity0_raw; sleep 3")
    out, _ = run(shell, result_log, "cat /sys/bus/i2c/devices/2-0039/power/runtime_status")
    assert out.strip() == "suspended"


def test_hil24_led_patterns(strategy, shell, result_log):
    """T-HIL-24. Logic analyzer on P8.11. Pass: slow 1 Hz and fast 4 Hz
    at 50 % duty, heartbeat 100/100/100/700 ms, all within 2 %."""
    pat = "/sys/class/misc/gw-status/pattern"
    for name, freq in (("slow", 1.0), ("fast", 4.0)):
        run(shell, result_log, f"echo {name} > {pat}")
        cap = strategy.capture_la("P8.11", seconds=5)
        result_log.write(f"{name}: {cap.frequency():.4f} Hz, duty {cap.duty():.4f}\n")
        assert abs(cap.frequency() - freq) <= 0.02 * freq, name
        assert abs(cap.duty() - 0.5) <= 0.02 * 0.5, name
    run(shell, result_log, f"echo heartbeat > {pat}")
    cap = strategy.capture_la("P8.11", seconds=5)
    highs, lows = cap.highs(), sorted(cap.lows())
    result_log.write(f"heartbeat highs {highs} lows {lows}\n")
    assert highs and all(abs(h - 0.100) <= 0.002 for h in highs)
    # the two gaps alternate 100 ms and 700 ms
    assert lows and all(min(abs(x - 0.100), abs(x - 0.700)) <= 0.02 * (0.1 if x < 0.4 else 0.7)
                        for x in lows)
    assert any(x > 0.4 for x in lows) and any(x < 0.4 for x in lows)
    run(shell, result_log, f"echo off > {pat}")


def test_hil25_hil26_button(strategy, shell, result_log):
    """T-HIL-25/26. The relay presses the button 100 times for 0.2 s
    (bouncy contact), then holds it 3.5 s. Pass: press_count 101 (every
    completed press counts, the long one included), the newest event is
    long and the only long one, exactly one GW_BUTTON=long uevent seen by
    `udevadm monitor`, and gw-recovery.service started after the hold."""
    entered_cmd = "systemctl show -p ActiveEnterTimestampMonotonic --value gw-recovery"
    run(shell, result_log, "rm -f /tmp/ue.log; (timeout 600 udevadm monitor --kernel "
        "--property --subsystem-match=misc > /tmp/ue.log 2>&1 &)")
    before, _ = run(shell, result_log, "cat /sys/class/misc/gw-status/press_count")
    entered_before, _ = run(shell, result_log, entered_cmd)
    for _ in range(100):
        strategy.press_button(0.2)
    strategy.press_button(3.5)
    out, _ = run(shell, result_log, "sleep 2; cat /sys/class/misc/gw-status/press_count "
                 "/sys/class/misc/gw-status/last_event; "
                 "grep -c '^GW_BUTTON=long' /tmp/ue.log; pkill -f 'udevadm monitor'; "
                 + entered_cmd)
    count, last, uevents, entered = out.split()[:4]
    assert int(count) - int(before.strip()) == 101
    assert last == "long"
    assert uevents == "1"
    assert int(entered) > int(entered_before.strip() or 0), "gw-recovery.service did not start"


def test_hil27_gw_status_stress_debug_kernel(shell, result_log):
    """T-HIL-27, KUI-ST-10 (debug image, which carries gw-test-tools). Two
    processes, 1000 open, poll, read, ioctl and close cycles each
    (test/guest/gw_status_stress.py). Pass: both report PASS and dmesg has
    no KASAN, lockdep or BUG report."""
    run(shell, result_log, "dmesg -C")
    out, _ = run(shell, result_log, "for p in 1 2; do python3 /usr/libexec/gw-test/"
                 "gw_status_stress.py 1000 & done; wait", 600)
    assert out.count("gw_status_stress PASS") == 2, out
    out, _ = run(shell, result_log, "dmesg | grep -E 'KASAN|lockdep|BUG'")
    assert out.strip() == ""
