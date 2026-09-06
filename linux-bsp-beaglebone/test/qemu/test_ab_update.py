# SPDX-License-Identifier: Apache-2.0
"""A/B updates, rollback and emulated power cuts in QEMU (M7e, M8e, M5e).

T-QEMU-03  U-Boot verifies the signed FIT; a tampered FIT is refused and
           the boot falls through to the other slot
T-QEMU-04  RAUC installs a verity bundle into the inactive slot; the custom
           backend switches slot; the trial boot is marked good
T-QEMU-05  a slot whose FIT never verifies is retried until bootlimit and
           altbootcmd returns to the old slot
T-FI-01..05 QEMU is killed (SIGKILL, no shutdown) at random points of the
           install, the fw_setenv, the trial boots, mark-good and telemetry
           writes, on a persistent SD image. GW_FI_RUNS sets the runs per
           test (50 for the full campaign, 10 by default).

What a disk image cannot show: an SD card can tear a sector, reorder
writes or lose its FTL state on a power cut; a file in the host page
cache cannot. Those cases are the hardware T-FI tests.
"""
import os
import pathlib
import random
import re
import struct
import time
import zlib

import pexpect
import pytest

from gwqemu import (ENV_OFF, ENV_SIZE, Gateway, active_env, debugfs, read_env, read_file,
                    write_file)

pytestmark = [pytest.mark.qemu, pytest.mark.slow]
RUNS = int(os.environ.get("GW_FI_RUNS", "10"))
BOOT_TIMEOUT = int(os.environ.get("GW_QEMU_BOOT_TIMEOUT", "1500"))
P_ROOT_A, P_ROOT_B, P_DATA = 2, 3, 4
# put the environment back to "A, no trial" with one write, over the console
RESET_ENV = ("printf 'slot A\\nupgrade_available 0\\nbootcount 0\\n' > /tmp/env.txt && "
             "fw_setenv -s /tmp/env.txt")


def write_env(img, **kv):
    """Write a new redundant environment copy offline, as fw_setenv would:
    the active copy's variables updated with kv, into the other copy, with
    the next flag value. The image must not be in use by QEMU."""
    copies = read_env(img)
    (va, fa, ea), (vb, fb, eb) = copies
    if va and vb:
        active = 0 if ((fa - fb) & 0xFF) < 0x80 else 1
    else:
        active = 0 if va else 1
    flag, env = (fa, ea) if active == 0 else (fb, eb)
    env = dict(env, **{k: str(v) for k, v in kv.items()})
    data = b"".join(f"{k}={v}".encode() + b"\0" for k, v in env.items()) + b"\0"
    data = data.ljust(ENV_SIZE - 5, b"\0")
    blk = struct.pack("<IB", zlib.crc32(data), (flag + 1) & 0xFF) + data
    with open(img, "r+b") as f:
        f.seek(ENV_OFF[1 - active])
        f.write(blk)
    assert {k: active_env(img).get(k) for k in kv} == {k: str(v) for k, v in kv.items()}


def journal_times(gw, unit):
    """Monotonic journal timestamps of this boot's lines for unit: [(t, text)]"""
    out = gw.ok(f"journalctl -b -o short-monotonic --no-hostname -u {unit}")
    return [(float(m.group(1)), m.group(2))
            for m in re.finditer(r"^\[\s*([\d.]+)\]\s+(.*)$", out, re.M)]


def drain(gw, quiet=0.3):
    """Everything the console printed since the last expect."""
    buf = ""
    while True:
        try:
            buf += gw.child.read_nonblocking(65536, timeout=quiet)
        except (pexpect.TIMEOUT, pexpect.EOF):
            return buf


def bundle_into_data(images, sd):
    b = (pathlib.Path(images) / "gateway.raucb").resolve()
    debugfs(sd, P_DATA, ["mkdir bundles"])
    write_file(sd, P_DATA, str(b), "bundles/next.raucb")


def corrupt_fit(sd, part, tmp):
    fit = bytearray(read_file(sd, part, "/boot/fitImage"))
    fit[len(fit) // 2] ^= 0xFF          # a byte inside the kernel image
    p = pathlib.Path(tmp) / "fit.bad"
    p.write_bytes(bytes(fit))
    write_file(sd, part, str(p), "/boot/fitImage")


def booted_slot(gw):
    return re.search(r"rauc\.slot=([AB])", gw.ok("cat /proc/cmdline")).group(1)


def gw_for(images, sd, logdir, name):
    return Gateway(images, sd, log=logdir / f"{name}.console.log")


def test_qemu03_fit_verified_and_tampered_refused(images, fresh_sd, tmp_path, logdir):
    with gw_for(images, fresh_sd, logdir, "T-QEMU-03") as gw:
        gw.wait_login()
        assert "sha256,rsa3072:gw-fit-2026+ OK" in gw.boot_log
        assert booted_slot(gw) == "A"
    corrupt_fit(fresh_sd, P_ROOT_A, tmp_path)
    with gw_for(images, fresh_sd, logdir, "T-QEMU-03-tampered") as gw:
        gw.wait_login()
        log = gw.boot_log
        assert re.search(r"Bad (Data )?Hash|Bad hash value", log), log[-2000:]
        assert "gw: slot A did not boot" in log
        assert booted_slot(gw) == "B"       # a good slot that fails falls through


def install(gw):
    out = gw.ok("rauc install /data/bundles/next.raucb", timeout=900)
    assert "Installing" in out or "succeeded" in out
    env = gw.ok("fw_printenv slot upgrade_available bootcount")
    assert "slot=B" in env and "upgrade_available=1" in env and "bootcount=0" in env


def test_qemu04_rauc_install_and_trial(images, fresh_sd, logdir):
    bundle_into_data(images, fresh_sd)
    with gw_for(images, fresh_sd, logdir, "T-QEMU-04") as gw:
        gw.wait_login()
        gw.ok("rauc status")
        install(gw)
        gw.run("reboot")
        gw.wait_login()
        assert booted_slot(gw) == "B"
        # gw-health judges the trial and marks it good
        for _ in range(60):
            if "upgrade_available=0" in gw.ok("fw_printenv upgrade_available"):
                break
            time.sleep(3)
        assert "upgrade_available=0" in gw.ok("fw_printenv upgrade_available")
        gw.ok("journalctl -b -u gw-health -o cat | grep -q healthy")
        st = gw.ok("rauc status --output-format=shell")
        assert "RAUC_SYSTEM_BOOTED_BOOTNAME='B'" in st


def test_qemu05_broken_slot_rolls_back(images, fresh_sd, tmp_path, logdir):
    bundle_into_data(images, fresh_sd)
    with gw_for(images, fresh_sd, logdir, "T-QEMU-05-install") as gw:
        gw.wait_login()
        install(gw)
        gw.ok("sync")
    gw.power_cut()
    corrupt_fit(fresh_sd, P_ROOT_B, tmp_path)
    with gw_for(images, fresh_sd, logdir, "T-QEMU-05") as gw:
        gw.wait_login(timeout=1800)
        log = gw.boot_log
        assert log.count("gw: trial boot failed, resetting to count it") >= 3, log[-3000:]
        assert "gw: boot limit reached in slot B, rolling back" in log
        assert booted_slot(gw) == "A"
        env = gw.ok("fw_printenv slot upgrade_available")
        assert "slot=A" in env and "upgrade_available=0" in env


def boots_somewhere(images, sd, logdir, name):
    with gw_for(images, sd, logdir, name) as gw:
        gw.wait_login(timeout=1800)
        return booted_slot(gw), gw


def test_fi01_power_cut_during_slot_write(images, fresh_sd, logdir):
    """Pass: always boots slot A after a cut mid-install (or B on trial if the
    cut came after RAUC set the primary); a final install works.

    The cut window is the measured length of one whole install on this host:
    the emulated card writes a slot in minutes, so a fixed window of seconds
    would only ever cut the start of the install."""
    bundle_into_data(images, fresh_sd)
    with gw_for(images, fresh_sd, logdir, "T-FI-01-calibrate") as gw:
        gw.wait_login()
        t0 = time.monotonic()
        install(gw)
        install_s = time.monotonic() - t0
        gw.ok(RESET_ENV)
        gw.ok("sync")
    print(f"T-FI-01: one install takes {install_s:.0f} s; cuts in 0..{1.1 * install_s:.0f} s")
    results = []
    for i in range(RUNS):
        gw = gw_for(images, fresh_sd, logdir, "T-FI-01")
        gw.start()
        gw.wait_login()
        gw.child.sendline("rauc install /data/bundles/next.raucb")
        time.sleep(random.uniform(0.0, 1.1 * install_s))
        gw.power_cut()
        env = active_env(fresh_sd)
        slot = env.get("slot")
        results.append(slot)
        assert slot in ("A", "B")
        if slot == "B":
            # the cut came after RAUC finished and set the primary: a trial
            assert env.get("upgrade_available") == "1"
            # put it back so every run starts from A
            gw.start(); gw.wait_login(timeout=1800)
            gw.ok(RESET_ENV)
            gw.power_cut()
        gw2 = gw_for(images, fresh_sd, logdir, "T-FI-01-check")
        gw2.start(); gw2.wait_login(timeout=1800)
        assert booted_slot(gw2) == "A", f"run {i}"
        gw2.power_cut()
    print(f"T-FI-01: primary after each cut: {results}")
    with gw_for(images, fresh_sd, logdir, "T-FI-01-final") as gw:
        gw.wait_login()
        install(gw)


def test_fi02_power_cut_during_fw_setenv(images, fresh_sd, logdir):
    """Pass: after a cut during the one fw_setenv that sets the new primary,
    at least one environment copy is valid and it names A or B."""
    for i in range(RUNS):
        gw = gw_for(images, fresh_sd, logdir, "T-FI-02")
        gw.start()
        gw.wait_login()
        gw.child.sendline("while :; do /usr/lib/rauc/uboot-backend.sh set-primary B; "
                          "/usr/lib/rauc/uboot-backend.sh set-state B bad; done")
        time.sleep(random.uniform(0.2, 3.0))
        gw.power_cut()
        copies = read_env(fresh_sd)
        assert any(valid for valid, _, _ in copies), f"run {i}: both copies invalid"
        assert active_env(fresh_sd).get("slot") in ("A", "B")
        gw2 = gw_for(images, fresh_sd, logdir, "T-FI-02-check")
        gw2.start(); gw2.wait_login(timeout=1800)
        gw2.ok(RESET_ENV)
        gw2.power_cut()


def test_fi03_power_cut_during_trial(images, fresh_sd, tmp_path, logdir):
    """Pass: while upgrade_available=1, bootcount never goes back to a lower
    value across cuts, and the trial ends in a rollback after bootlimit."""
    bundle_into_data(images, fresh_sd)
    with gw_for(images, fresh_sd, logdir, "T-FI-03-install") as gw:
        gw.wait_login()
        install(gw)
    corrupt_fit(fresh_sd, P_ROOT_B, tmp_path)   # every trial boot fails
    last = 0
    for i in range(RUNS):
        gw = gw_for(images, fresh_sd, logdir, "T-FI-03")
        gw.start()
        time.sleep(random.uniform(0.5, 8.0))
        gw.power_cut()
        env = active_env(fresh_sd)
        if env.get("upgrade_available") != "1":
            assert env.get("slot") == "A"      # rolled back
            break
        n = int(env.get("bootcount", "0"))
        assert n >= last, f"run {i}: bootcount went from {last} to {n}"
        last = n
    slot, gw = boots_somewhere(images, fresh_sd, logdir, "T-FI-03-final")
    assert slot == "A"
    gw.stop()


def test_fi04_power_cut_around_mark_good(images, fresh_sd, logdir):
    """Pass: a cut anywhere around mark-good in a healthy trial boot leaves
    either the trial pending (slot B, upgrade_available=1) or B marked good;
    never anything else, never a rollback; the next boot completes the trial.

    Every run starts from a fresh trial (slot B, upgrade_available=1,
    bootcount 0, written offline), so cuts cannot add up to bootlimit. The
    cut is timed from gw-health's "healthy" journal line, which it logs just
    before it runs rauc status mark-good, over a window of 1.5 times the
    measured time from that line to the end of the unit, plus a second."""
    bundle_into_data(images, fresh_sd)
    with gw_for(images, fresh_sd, logdir, "T-FI-04-install") as gw:
        gw.wait_login()
        install(gw)
    # calibration: one uncut trial boot, timed from the journal
    with gw_for(images, fresh_sd, logdir, "T-FI-04-calibrate") as gw:
        gw.wait_login()
        assert booted_slot(gw) == "B"
        lines = journal_times(gw, "gw-health")
        healthy = [t for t, s in lines if "gw-health: healthy" in s]
        # systemd names the unit by its Description ("Finished Gateway health
        # check ..."), so time the end of mark-good from RAUC's own line
        finished = [t for t, s in lines if "marked slot(s)" in s and "as good" in s]
        assert healthy and finished, lines
        mark_good_s = finished[-1] - healthy[-1]
        assert "upgrade_available=0" in gw.ok("fw_printenv upgrade_available")
    window = 1.5 * mark_good_s + 1.0
    print(f"T-FI-04: healthy to mark-good done in {mark_good_s:.2f} s; cuts in 0..{window:.2f} s")
    outcomes = []
    for i in range(RUNS):
        write_env(fresh_sd, slot="B", upgrade_available=1, bootcount=0)
        gw = gw_for(images, fresh_sd, logdir, "T-FI-04")
        gw.start()
        gw.wait_login(timeout=BOOT_TIMEOUT, settle=False)
        gw.child.sendline("journalctl -b -f -n 1000 -o cat -u gw-health | "
                          "grep -m1 -q 'gw-health: healthy' && echo FI04''-GO")
        gw.expect("FI04-GO", timeout=BOOT_TIMEOUT)
        time.sleep(random.uniform(0.0, window))
        gw.power_cut()
        env = active_env(fresh_sd)
        state = (env.get("slot"), env.get("upgrade_available"))
        assert state in (("B", "1"), ("B", "0")), f"run {i}: {env}"
        if state == ("B", "1"):
            assert env.get("bootcount") == "1", f"run {i}: {env}"
        outcomes.append("pending" if state == ("B", "1") else "marked")
        # the next boot completes the trial: B again, marked good
        with gw_for(images, fresh_sd, logdir, "T-FI-04-next") as gw2:
            gw2.wait_login(timeout=BOOT_TIMEOUT)
            assert booted_slot(gw2) == "B", f"run {i}"
            env2 = gw2.ok("fw_printenv slot upgrade_available")
            assert "slot=B" in env2 and "upgrade_available=0" in env2, f"run {i}: {env2}"
    print(f"T-FI-04: outcomes {outcomes}")


def test_fi05_power_cut_during_telemetry(images, fresh_sd, logdir):
    """Pass: PRAGMA integrity_check is ok after every cut, and the newest
    sample is no more than about a second older than the cut.

    Samples carry their CAN receive time (SO_TIMESTAMP, CLOCK_REALTIME) and
    gatewayd commits once per second. Before the cut the guest prints its
    wall clock on the console every 0.2 s; the last value the host saw is
    the cut time on the guest's clock (late by at most the print period and
    the console delay). The newest stored sample must be within LOSS_S of
    it: one flush period plus that slack."""
    LOSS_S = 2.0
    # the sqlite3 shell, not python3: the image's python3 has no sqlite3 module
    query = ("sqlite3 /data/gatewayd/telemetry.db "
             "\"select 'IC ' || group_concat(integrity_check, ' ') from pragma_integrity_check; "
             "select 'MAXTS ' || coalesce(max(ts_ns), 0) from samples;\"")
    for i in range(RUNS):
        gw = gw_for(images, fresh_sd, logdir, "T-FI-05")
        gw.start()
        gw.wait_login()
        before = int(re.search(r"MAXTS (\d+)", gw.ok(query)).group(1))
        gw.ok("(python3 /usr/libexec/gw-test/node_sim.py --iface can1 --nodes 1,2,3 "
              ">/dev/null 2>&1 &)")
        # wait until samples of this boot are committed
        for _ in range(60):
            if int(re.search(r"MAXTS (\d+)", gw.ok(query)).group(1)) > before:
                break
            time.sleep(1)
        else:
            pytest.fail(f"run {i}: no samples stored")
        # busybox date has no %N, so python3 prints the wall clock; the
        # random delay starts at its first tick (python3 starts slowly in TCG)
        gw.child.sendline("python3 -u -c \"import time,itertools; "
                          "[(print('FI05T=%.3f' % time.time()), time.sleep(0.2)) "
                          "for _ in itertools.count()]\"")
        gw.expect(r"FI05T=\d+\.\d+", timeout=120)
        time.sleep(random.uniform(5.0, 20.0))
        ticks = re.findall(r"FI05T=(\d+\.\d+)", drain(gw))
        gw.power_cut()
        assert ticks, f"run {i}: no clock ticks on the console"
        cut_guest = float(ticks[-1])
        gw.start()
        gw.wait_login()
        gw.ok("systemctl stop gatewayd")
        out = gw.ok(query)
        # the console ends lines in \r\r\n
        assert re.search(r"^IC ok\s*$", out, re.M), f"run {i}: {out}"
        newest = int(re.search(r"MAXTS (\d+)", out).group(1)) / 1e9
        assert cut_guest - newest <= LOSS_S, \
            f"run {i}: newest sample {cut_guest - newest:.2f} s before the cut"
        gw.power_cut()
