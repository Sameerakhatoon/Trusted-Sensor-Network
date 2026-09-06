# SPDX-License-Identifier: Apache-2.0
"""M10 Me: PREEMPT_RT smoke test in QEMU (RT-LAT-01, spec 8a).

This boots qemu_arm_gateway_rt and proves three things only:

1. the RT kernel boots and announces itself (uname -v carries PREEMPT_RT);
2. the IRQ-thread model is in effect (irq/NN-... kernel threads exist, which
   a non-RT kernel does not have);
3. the bench runs: run-latency.sh classifies the kernel as "rt", cyclictest
   completes and writes a histogram with Min/Avg/Max summary lines.

It is a SMOKE TEST, never a measurement. QEMU runs -cpu cortex-a15 -smp 1
under TCG, so the latency it reports is the host's scheduling noise, not the
board's. The real latency bound is measured on the board (T-HIL-32 to
T-HIL-35, docs/results/latency.md), which stays pending hardware.

GW_QEMU_RT_IMAGES points at the RT images (default
~/bsp-build/out/qemu_arm_gateway_rt/images); the test is marked slow:
    pytest -m slow test/qemu/test_rt_smoke.py
"""
import os
import pathlib
import re

import pytest

from gwqemu import Gateway, copy_sd

pytestmark = [pytest.mark.qemu, pytest.mark.slow]

RT_IMAGES = pathlib.Path(os.environ.get(
    "GW_QEMU_RT_IMAGES",
    os.path.expanduser("~/bsp-build/out/qemu_arm_gateway_rt/images")))
CAPTURE_DIR = pathlib.Path(os.environ.get(
    "GW_RT_CAPTURE_DIR",
    str(pathlib.Path(__file__).resolve().parents[2] / "docs/results/rt-smoke-captures")))
# a short run: this is a smoke test, the numbers are discarded
DURATION_S = int(os.environ.get("GW_RT_SMOKE_DURATION", "60"))
BOOT_TIMEOUT = int(os.environ.get("GW_QEMU_BOOT_TIMEOUT", "2400"))


def _boot_to_shell(gw):
    """Log in and let systemd settle, failing fast on the two ways the RT
    image has been seen to go wrong under TCG on a loaded host: udev
    coldplug so slow that /dev/mmcblk0p4 times out and systemd drops to
    emergency mode, and a guest that reboots itself after the login prompt.

    While systemd settles, the journal is followed on the console so that
    whatever starts a shutdown is in the console log, not lost with it."""
    i = gw.expect([r"login:", r"You are in emergency mode", r"reboot: Restarting system"],
                  timeout=BOOT_TIMEOUT)
    assert i == 0, ("emergency mode (a device or mount timed out during boot)" if i == 1
                    else "the guest rebooted before the login prompt")
    gw.child.sendline("root")
    gw.expect(r"# ", timeout=120)
    gw.child.sendline("export PS1='GW''TEST# ' PAGER=cat SYSTEMD_PAGER=cat "
                      "SYSTEMD_COLORS=0; stty -echo cols 250")
    gw.child.expect_exact("GWTEST# ", timeout=120)
    gw.ok("(journalctl -f -n 0 -o short-monotonic --no-pager >/dev/console 2>&1 &"
          " echo $! >/run/a1-jf.pid)")
    gw.child.sendline("systemctl is-system-running --wait; echo SETTLED=$?")
    i = gw.expect([r"SETTLED=\d+", r"reboot: Restarting system"], timeout=BOOT_TIMEOUT)
    assert i == 0, "the guest rebooted itself while systemd settled (journal in the console log)"
    words = re.findall(r"^(running|degraded|maintenance|starting|stopping)\s*$",
                       gw.child.before, re.M)
    state = words[-1] if words else "unknown"
    gw.child.expect_exact("GWTEST# ", timeout=60)
    gw.run("kill $(cat /run/a1-jf.pid)", timeout=60)
    gw.run("sleep 1", timeout=60)
    failed, _ = gw.run("systemctl --failed --no-legend --plain", timeout=120)
    warn, _ = gw.run("journalctl -b -p warning --no-pager -o short-monotonic", timeout=300)
    (CAPTURE_DIR / "boot-state.txt").write_text(
        f"is-system-running: {state}\n"
        f"failed units:\n{failed}\n")
    (CAPTURE_DIR / "boot-warnings.txt").write_text(warn + "\n")
    return state


def test_rt_kernel_smoke(tmp_path, logdir):
    if not (RT_IMAGES / "sdcard.img").exists():
        pytest.skip("no QEMU RT image built (GW_QEMU_RT_IMAGES)")
    CAPTURE_DIR.mkdir(parents=True, exist_ok=True)
    logdir.mkdir(parents=True, exist_ok=True)
    sd = copy_sd(RT_IMAGES, tmp_path / "sdcard.img")
    gw = Gateway(RT_IMAGES, sd, log=logdir / "rt-smoke.console.log")
    try:
        gw.start()
        _boot_to_shell(gw)
        # 1. the RT kernel booted and says so
        uname_v = gw.ok("uname -v")
        assert "PREEMPT_RT" in uname_v, uname_v
        (CAPTURE_DIR / "uname.txt").write_text(gw.ok("uname -a") + "\n")
        # the running config confirms it, not just the banner string
        cfg = gw.ok("zcat /proc/config.gz | grep -E '^CONFIG_(PREEMPT_RT|HZ)='")
        assert "CONFIG_PREEMPT_RT=y" in cfg, cfg

        # 2. PREEMPT_RT forces IRQ handlers into threads named irq/NN-...
        # (read from /proc so that it does not depend on the ps applet)
        irq_threads = gw.ok("cat /proc/[0-9]*/comm 2>/dev/null | grep '^irq/' | sort")
        assert irq_threads.strip(), "no irq/NN-... threads"
        (CAPTURE_DIR / "irq-threads.txt").write_text(irq_threads + "\n")

        # run-latency.sh writes to /data/rt: /data must be mounted read-write
        gw.ok("findmnt -n -o OPTIONS /data | grep -q '^rw'")

        # 3. the bench runs and classifies this kernel as rt
        out = gw.ok(f"run-latency.sh idle {DURATION_S}", timeout=DURATION_S + 300)
        assert "(rt kernel" in out, out
        # pull the results directory out of the final line
        rt_dir = out.rsplit("results in ", 1)[1].split(" ", 1)[0].strip()
        hist = gw.ok(f"cat {rt_dir}/histogram.txt")
        summ = gw.ok(f"cat {rt_dir}/summary.txt")
        assert "# Min Latencies:" in hist and "# Max Latencies:" in hist
        assert "# Min Latencies:" in summ
        (CAPTURE_DIR / "histogram.txt").write_text(hist + "\n")
        (CAPTURE_DIR / "summary.txt").write_text(summ + "\n")
        (CAPTURE_DIR / "config.txt").write_text(gw.ok(f"cat {rt_dir}/config.txt") + "\n")
        (CAPTURE_DIR / "system.txt").write_text(gw.ok(f"cat {rt_dir}/system.txt") + "\n")
    finally:
        gw.stop()
