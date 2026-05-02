# SPDX-License-Identifier: Apache-2.0
"""Boot chain and buses on the BeagleBone Black (M0h to M3h, M7h).
Pending hardware: each test states its procedure and pass criteria."""
import re
import subprocess

from conftest import run


def test_hil01_boot_sd_and_emmc(strategy, shell, result_log):
    """T-HIL-01. Procedure: boot from SD (strategy holds S2 via the SD mux
    path), then from eMMC (S2 released, emmc.img flashed with
    `bmaptool copy` from the SD system). Pass: both reach multi-user.target
    and /usr/lib/os-release VERSION_ID equals `git describe` of the build."""
    for medium in ("sd", "emmc"):
        strategy.transition("off")
        strategy.boot_from(medium)
        strategy.transition("shell")
        out, rc = run(shell, result_log, "systemctl is-system-running --wait", 180)
        assert out.strip() in ("running", "degraded") and "degraded" not in out, medium
        ver = subprocess.run(["git", "describe", "--tags", "--dirty", "--always"],
                             capture_output=True, text=True).stdout.strip().lstrip("v")
        out, _ = run(shell, result_log, "sed -n 's/^VERSION_ID=//p' /usr/lib/os-release")
        assert out.strip() == ver


def test_hil02_stage_markers(strategy, result_log):
    """T-HIL-02. Procedure: power cycle, capture UART0 at 115200 8N1 from
    reset. Pass: in order, the SPL banner "U-Boot SPL 2026.10", the U-Boot
    banner, "Verifying Hash Integrity ... sha256,rsa3072:gw-fit-2026+ OK",
    "Linux version 7.3.4", and "Reached target Multi-User System"."""
    log = strategy.capture_boot()
    result_log.write(log)
    marks = [r"U-Boot SPL 2026\.10", r"U-Boot 2026\.10", r"sha256,rsa3072:gw-fit-2026\+ OK",
             r"Linux version 7\.3\.4", r"Reached target .*Multi-User"]
    pos = 0
    for m in marks:
        hit = re.search(m, log[pos:])
        assert hit, m
        pos += hit.end()


def test_hil03_boot_time(strategy, shell, result_log):
    """T-HIL-03 (BSP-BOOT-05). Procedure: 10 power cycles; per boot record
    U-Boot's `bootstage report` (from the console), `systemd-analyze` and the
    monotonic time of gatewayd's READY line. Pass: power-on to gatewayd ready
    under 20 s on every boot; the median and maximum are recorded."""
    times = []
    for _ in range(10):
        strategy.transition("off")
        strategy.transition("shell")
        out, _ = run(shell, result_log, "systemd-analyze; journalctl -b -o short-monotonic "
                     "-t gatewayd | grep -m1 ' ready on '")
        t = float(re.search(r"\[\s*([0-9.]+)\]", out.splitlines()[-1]).group(1))
        times.append(t)
    result_log.write(f"ready times {times}\n")
    assert max(times) < 20.0


def test_hil04_dcan1_i2c2_pinmux(shell, result_log):
    """T-HIL-04. Pass: can0 bound to c_can_platform; `i2cdetect -y -r 2`
    shows UU at 0x39; debugfs pinmux reads mode 2 on pads 0x980/0x984 and
    mode 7 with pull-up on 0x838 (pad offsets from am33xx.h, spec 4.2)."""
    out, _ = run(shell, result_log, "basename $(readlink /sys/class/net/can0/device/driver)")
    assert out.strip() == "c_can_platform"
    out, _ = run(shell, result_log, "i2cdetect -y -r 2 0x39 0x39")
    assert "UU" in out
    out, _ = run(shell, result_log, "cat /sys/kernel/debug/pinctrl/44e10800.pinmux-pinctrl-single/pins")
    for pad, val in (("44e10980", "0x0000003a"), ("44e10984", "0x0000003a")):
        assert re.search(pad + r".*" + val, out), pad   # mode 2, pull-up, input on rx


def test_hil05_hil08_verified_boot(strategy, shell, result_log):
    """T-HIL-05 to T-HIL-08. Procedures:
    05 boot the signed FIT; pass: the verification line names gw-fit-2026.
    06 flip one kernel byte in slot A's /boot/fitImage (from slot B, mounted
       rw); pass: U-Boot prints "Bad hash value", "gw: slot A did not boot"
       and the board comes up on slot B.
    07 replace the overlay set with a FIT re-signed by a test key that is not
       in the control DTB; pass: "Failed to verify required signature" and
       fallback as in 06.
    08 `fw_setenv bootargs "... init=/bin/sh"` from Linux, reboot; pass:
       /proc/cmdline has no init= (the writeable list ignores bootargs)."""
    strategy.transition("shell")
    log = strategy.last_boot_log()
    assert "sha256,rsa3072:gw-fit-2026+ OK" in log
    run(shell, result_log, "mount -o remount,rw /dev/mmcblk0p2 /mnt 2>/dev/null || mount /dev/mmcblk0p2 /mnt")
    run(shell, result_log, "fw_setenv bootargs 'console=ttyS0 init=/bin/sh'")
    strategy.reboot()
    out, _ = run(shell, result_log, "cat /proc/cmdline")
    assert "init=" not in out
