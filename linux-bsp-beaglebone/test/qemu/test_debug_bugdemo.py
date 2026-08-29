# SPDX-License-Identifier: Apache-2.0
"""M11 Me: KASAN, lockdep and an oops from bugdemo.ko on the QEMU debug image.

This is the emulator side of DBG-K-03/06 (the board side is T-HIL-36 to
T-HIL-39). It boots qemu_arm_gateway_debug (generic KASAN outline, KFENCE,
PROVE_LOCKING, DEBUG_ATOMIC_SLEEP, ftrace) and drives bugdemo's debugfs
triggers, then asserts that each checker fired and that the report names
the planted function.

Getting past the debug U-Boot. The debug image builds U-Boot with
uboot-debug.fragment, which turns CONFIG_ENV_WRITEABLE_LIST off. Without
the writeable list U-Boot imports the stored environment whole instead of
merging its three writeable variables (slot, upgrade_available, bootcount)
onto the compiled-in default, and the stored copy on the SD card holds only
those three. So bootcmd, gw_try and the board variables are gone after
"Loading Environment from MMC", autoboot has nothing to run (no "Hit any
key" countdown), and "boot" at the prompt does nothing. post-image.sh
now stores the full default environment for the debug images,
which then count down for 3 s. The harness handles both: it stops the
countdown if there is one, restores the compiled-in default (env default
-a) only when bootcmd is empty, and runs bootcmd itself. That is the
image's own boot logic, unchanged; nothing is saved back to the card.

kasan_multi_shot. KASAN reports only the first bug of a boot unless
kasan_multi_shot is on the kernel command line. bootargs are rebuilt by
gw_try from gw_board_args on every boot, and the debug U-Boot is
interactive, so the harness appends kasan_multi_shot to gw_board_args at
the prompt for this boot only. Both KASAN bugs are then captured in one
boot. Two more arguments go in the same way, because the KASAN and lockdep
kernel under TCG is slow: kmemleak=off (kmemleak's scans cost time and the
test does not assert kmemleak) and systemd.default_device_timeout_sec=3600
(udev coldplug has taken more than the 20 min device timeout of the QEMU
overlay, and the boot then ends in emergency mode). The test fails at once,
with that reason, if the boot reaches emergency mode or systemd freezes. lockdep switches itself off once the kernel is tainted (a KASAN
report taints it), so the AB-BA inversion runs first, then the two KASAN
bugs, and the oops last because it kills the writing task.

The captured dmesg of each trigger is written under GW_DEBUG_CAPTURE_DIR
(default docs/results/debug-captures/) so the run can be committed as the
M11 evidence.

Boots are slow (the emulated SD card reads at ~0.3 MB/s and the kernel is
KASAN-instrumented), so the test is marked slow and qemu:
    pytest -m slow test/qemu/test_debug_bugdemo.py
"""
import os
import pathlib

import pytest

from gwqemu import Gateway, copy_sd

pytestmark = [pytest.mark.qemu, pytest.mark.slow]

DEBUG_IMAGES = pathlib.Path(os.environ.get(
    "GW_QEMU_DEBUG_IMAGES",
    os.path.expanduser("~/bsp-build/out/qemu_arm_gateway_debug/images")))
CAPTURE_DIR = pathlib.Path(os.environ.get(
    "GW_DEBUG_CAPTURE_DIR",
    str(pathlib.Path(__file__).resolve().parents[2] / "docs/results/debug-captures")))
UBOOT_PROMPT = r"=> "
BOOT_TIMEOUT = int(os.environ.get("GW_QEMU_BOOT_TIMEOUT", "2400"))
# appended to gw_board_args at the U-Boot prompt for this boot only
EXTRA_ARGS = ("kasan_multi_shot", "kmemleak=off", "systemd.default_device_timeout_sec=3600")


def _uboot(gw, cmd, timeout=120):
    """One command at the U-Boot prompt; returns its output."""
    gw.child.sendline(cmd)
    gw.child.expect(UBOOT_PROMPT, timeout=timeout)
    return gw.child.before


def _boot(tmp_path, logdir):
    if not (DEBUG_IMAGES / "sdcard.img").exists():
        pytest.skip("no QEMU debug image built (GW_QEMU_DEBUG_IMAGES)")
    CAPTURE_DIR.mkdir(parents=True, exist_ok=True)
    logdir.mkdir(parents=True, exist_ok=True)
    sd = copy_sd(DEBUG_IMAGES, tmp_path / "sdcard.img")
    gw = Gateway(DEBUG_IMAGES, sd, log=logdir / "debug-bugdemo.console.log")
    try:
        _boot_to_shell(gw)
    except BaseException:
        gw.stop()
        raise
    return gw


def _boot_to_shell(gw):
    gw.start()
    # An image whose environment is intact counts down; stop it there so
    # kasan_multi_shot can be added. The current image goes straight to the
    # prompt (see the module docstring).
    i = gw.expect([r"Hit any key to stop autoboot", UBOOT_PROMPT], timeout=1200)
    if i == 0:
        gw.child.send("\r")
        gw.expect(UBOOT_PROMPT, timeout=60)
    _uboot(gw, 'if test -z "${bootcmd}"; then env default -a; fi')
    _uboot(gw, f'setenv gw_board_args "${{gw_board_args}} {" ".join(EXTRA_ARGS)}"')
    out = _uboot(gw, "printenv bootcmd gw_board_args")
    assert "bootcmd=" in out and all(a in out for a in EXTRA_ARGS), out
    gw.child.sendline("run bootcmd")
    i = gw.expect([r"login:", r"You are in emergency mode", r"Freezing execution"],
                  timeout=BOOT_TIMEOUT)
    assert i == 0, ("emergency mode (a device or mount timed out during boot)" if i == 1
                    else "systemd failed to start up and froze (PID 1)")
    gw.child.sendline("root")
    gw.expect(r"# ", timeout=120)
    gw.child.sendline("export PS1='GW''TEST# ' PAGER=cat SYSTEMD_PAGER=cat "
                      "SYSTEMD_COLORS=0; stty -echo cols 250")
    gw.child.expect_exact("GWTEST# ", timeout=120)
    gw.run("systemctl is-system-running --wait", timeout=BOOT_TIMEOUT)
    cmdline = gw.ok("cat /proc/cmdline")
    for a in EXTRA_ARGS:
        assert a in cmdline.split(), (a, cmdline)
    # the debug image announces itself (post-build.sh)
    gw.ok("test -e /etc/gateway-debug-image")
    # confirm the kernel really is the debug kernel before trusting a report
    cfg = gw.ok("zcat /proc/config.gz | grep -E '^CONFIG_(KASAN|PROVE_LOCKING)='")
    assert "CONFIG_KASAN=y" in cfg, cfg
    assert "CONFIG_PROVE_LOCKING=y" in cfg, cfg
    gw.ok("modprobe bugdemo")
    gw.ok("test -d /sys/kernel/debug/bugdemo || mount -t debugfs none /sys/kernel/debug")
    gw.ok("test -e /sys/kernel/debug/bugdemo/oob")


def _trigger(gw, name, capture):
    """Fire one bugdemo trigger and return the dmesg it produced.

    The write runs in a forked child (sh -c), not the login shell: the oops
    trigger faults in kernel context and the kernel kills the writing task,
    so doing the write directly in the pexpect session's shell would kill the
    session. The child takes the fault instead; the login shell survives to
    read dmesg. rc is not checked for the same reason (the child is killed).
    """
    gw.ok("dmesg -c >/dev/null")           # clear so the capture is just this bug
    gw.run(f"sh -c 'echo 1 > /sys/kernel/debug/bugdemo/{name}'", timeout=120)
    gw.run("sleep 2", timeout=60)          # let the report finish printing
    out, _ = gw.run("dmesg", timeout=120)
    (CAPTURE_DIR / capture).write_text(out + "\n")
    return out


def test_bugdemo_kasan_lockdep_oops(tmp_path, logdir):
    """DBG-K-03: AB-BA inversion (lockdep), slab-out-of-bounds and
    use-after-free (KASAN, kasan_multi_shot) and a NULL dereference (oops)
    in one boot, each naming its planted function.

    Before the injected bugs, the clean driver paths must pass: the whole boot
    ran gatewayd and every driver probe under KASAN and lockdep, and the
    AS7341 driver exercise (T-QEMU-06) runs here too, all with no sanitizer or
    lockdep splat in the boot's kernel log. That is the "clean build passing" half of the demo: the
    sanitizers are silent on correct code and loud on the planted bugs."""
    gw = _boot(tmp_path, logdir)
    try:
        # clean build passing, part 1: the boot exercised gatewayd and the
        # driver probes under KASAN and lockdep with no splat
        boot_dmesg = gw.ok("dmesg")
        (CAPTURE_DIR / "qemu-clean-boot-dmesg.txt").write_text(boot_dmesg + "\n")
        for bad in ("BUG: KASAN", "slab-out-of-bounds", "use-after-free",
                    "possible circular locking dependency", "WARNING: possible"):
            assert bad not in boot_dmesg, f"{bad} in the clean boot dmesg"
        assert gw.ok("systemctl is-active gatewayd") == "active"
        # clean build passing, part 2: the AS7341 driver exercise (T-QEMU-06:
        # register sequences, SMUX, the EIO timeout, a clean unbind) under
        # KASAN and lockdep. The driver module is loaded first: on this
        # kernel udev's modalias load takes longer than the stub's 60 s wait
        # for the first probe. The stub's own timings (1 s polls, the
        # driver's 100 ms SMUX timeout against a 1 ms emulator loop) are set
        # for the production kernel, so its functional verdict is recorded,
        # not asserted; what this test asserts is that the sanitizers stay
        # silent while the driver runs every path the stub reaches.
        gw.ok("modprobe as7341", timeout=600)
        stub, stub_rc = gw.run("/usr/libexec/gw-test/as7341-stub.sh", timeout=1800)
        (CAPTURE_DIR / "qemu-clean-as7341.txt").write_text(
            f"{stub}\n(as7341-stub.sh exit status {stub_rc})\n")
        # the stub clears the ring buffer (dmesg -C), so check the journal's
        # copy of every kernel message of this boot instead
        clean_after = gw.ok("journalctl -k -b --no-pager -o cat", timeout=600)
        for bad in ("BUG: KASAN", "slab-out-of-bounds", "use-after-free",
                    "possible circular locking dependency", "WARNING: possible"):
            assert bad not in clean_after, f"{bad} during the AS7341 exercise"

        # the injected bugs: lockdep first, before a KASAN report taints the
        # kernel and turns it off, the oops last. All four are fired and
        # captured before anything is asserted, so that one wrong
        # expectation does not cost the captures of an hour-long boot.
        lock = _trigger(gw, "abba", "qemu-lockdep-abba.txt")
        oob = _trigger(gw, "oob", "qemu-kasan-oob.txt")
        uaf = _trigger(gw, "uaf", "qemu-kasan-uaf.txt")
        oops = _trigger(gw, "oops", "qemu-oops-null.txt")
    finally:
        gw.stop()

    # take_ab() and take_ba() are static and get inlined, so lockdep names
    # their caller, bugdemo_abba(), and the two mutexes
    assert "possible circular locking dependency detected" in lock, lock
    assert "bugdemo_abba" in lock, lock
    assert "(lock_a)" in lock and "(lock_b)" in lock, lock

    assert "BUG: KASAN: slab-out-of-bounds in bugdemo_oob" in oob, oob
    assert "Write of size 1" in oob, oob

    # the second KASAN report of the boot: only kasan_multi_shot allows it.
    # Linux 7.3.4 names the slab case "slab-use-after-free".
    assert "BUG: KASAN:" in uaf and "use-after-free in bugdemo_uaf" in uaf, uaf
    assert "Read of size 1" in uaf, uaf
    assert "Freed by task" in uaf, uaf

    assert ("Unable to handle kernel NULL pointer dereference" in oops
            or "Oops" in oops), oops
    assert "bugdemo_oops" in oops, oops
