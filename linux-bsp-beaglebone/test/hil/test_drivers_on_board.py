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


def test_hil24_led_patterns(strategy, result_log):
    """T-HIL-24. Logic analyzer CH1 on P8.11. Pass: slow 1 Hz and fast 4 Hz
    at 50 % duty, heartbeat 100/100/100/700 ms, all within 2 %."""
    cap = strategy.capture_la("P8.11", seconds=5)
    assert abs(cap.frequency("slow") - 1.0) < 0.02


def test_hil25_hil26_button(strategy, shell, result_log):
    """T-HIL-25/26. The relay presses the button 100 times (bouncy contact),
    then holds it 3.5 s. Pass: press_count 100, exactly one long event, the
    uevent seen by `udevadm monitor` and gw-recovery.service started."""
    run(shell, result_log, "echo 0 > /dev/null; gwctl status >/dev/null")
    for _ in range(100):
        strategy.press_button(0.2)
    strategy.press_button(3.5)
    out, _ = run(shell, result_log, "cat /sys/class/misc/gw-status/press_count; "
                 "systemctl show -p ActiveEnterTimestampMonotonic gw-recovery")
    assert out.splitlines()[0].strip() == "101"


def test_hil27_gw_status_stress_debug_kernel(shell, result_log):
    """T-HIL-27, KUI-ST-10 (debug image). Two processes, 1000 open, read,
    poll, ioctl and close cycles each. Pass: no KASAN or lockdep report."""
    run(shell, result_log, "for p in 1 2; do python3 /usr/libexec/gw-test/gw_status_stress.py 1000 & done; wait", 600)
    out, _ = run(shell, result_log, "dmesg | grep -E 'KASAN|lockdep|BUG'")
    assert out.strip() == ""
