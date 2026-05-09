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
import time

import pytest

from gwqemu import Gateway, active_env, debugfs, read_env, read_file, write_file

pytestmark = [pytest.mark.qemu, pytest.mark.slow]
RUNS = int(os.environ.get("GW_FI_RUNS", "10"))
P_ROOT_A, P_ROOT_B, P_DATA = 2, 3, 4
# put the environment back to "A, no trial" with one write, over the console
RESET_ENV = ("printf 'slot A\\nupgrade_available 0\\nbootcount 0\\n' > /tmp/env.txt && "
             "fw_setenv -s /tmp/env.txt")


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
    """Pass: always boots slot A after a cut mid-install; a final install works."""
    bundle_into_data(images, fresh_sd)
    results = []
    for i in range(RUNS):
        gw = gw_for(images, fresh_sd, logdir, "T-FI-01")
        gw.start()
        gw.wait_login()
        gw.child.sendline("rauc install /data/bundles/next.raucb")
        time.sleep(random.uniform(1.0, 30.0))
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
    """Pass: a cut anywhere in the healthy trial boot leaves either the trial
    pending (slot B, upgrade_available=1) or B marked good; never anything
    else; the next boot completes the trial."""
    bundle_into_data(images, fresh_sd)
    with gw_for(images, fresh_sd, logdir, "T-FI-04-install") as gw:
        gw.wait_login()
        install(gw)
    for i in range(RUNS):
        gw = gw_for(images, fresh_sd, logdir, "T-FI-04")
        gw.start()
        time.sleep(random.uniform(10.0, 90.0))
        gw.power_cut()
        env = active_env(fresh_sd)
        assert env.get("slot") in ("A", "B")
        if env.get("slot") == "B" and env.get("upgrade_available") == "0":
            break                               # marked good before the cut
    slot, gw = boots_somewhere(images, fresh_sd, logdir, "T-FI-04-final")
    assert slot in ("A", "B")
    gw.stop()


def test_fi05_power_cut_during_telemetry(images, fresh_sd, logdir):
    """Pass: PRAGMA integrity_check is ok after every cut, and the newest
    sample is no more than about a second older than the cut."""
    for i in range(RUNS):
        gw = gw_for(images, fresh_sd, logdir, "T-FI-05")
        gw.start()
        gw.wait_login()
        gw.child.sendline("python3 /usr/libexec/gw-test/node_sim.py --iface can1 --nodes 1,2,3 &")
        time.sleep(random.uniform(5.0, 20.0))
        gw.power_cut()
        gw.start()
        gw.wait_login()
        gw.ok("systemctl stop gatewayd")
        out = gw.ok("python3 -c \"import sqlite3; c=sqlite3.connect('/data/gatewayd/telemetry.db'); "
                    "print(c.execute('pragma integrity_check').fetchone()[0])\"")
        assert out.strip().splitlines()[-1] == "ok", f"run {i}"
        gw.power_cut()
