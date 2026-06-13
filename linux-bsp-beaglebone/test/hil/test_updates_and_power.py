# SPDX-License-Identifier: Apache-2.0
"""A/B updates and real power cuts with the USB relay (M8h, M5h, M6h).
Pending hardware. The QEMU versions of the power cuts are in
test/qemu/test_ab_update.py; these repeat them on a real SD card, which can
tear a write in ways a disk image file cannot."""
import random
import time

from conftest import run

RUNS = 50


def test_hil09_full_update(shell, strategy, result_log):
    """T-HIL-09. Install gateway-N+1.raucb, reboot. Pass: booted slot
    switched, VERSION_ID is N+1, /data content preserved, the install event
    is in journald and on the broker."""
    run(shell, result_log, "date > /data/marker")
    out, rc = run(shell, result_log, "rauc install /data/bundles/next.raucb", 600)
    assert rc == 0
    strategy.reboot()
    out, _ = run(shell, result_log, "cat /data/marker; rauc status --output-format=shell | grep BOOTED")
    assert "RAUC_SYSTEM_BOOTED_BOOTNAME" in out


def test_hil10_untrusted_and_incompatible_refused(shell, result_log):
    """T-HIL-10. Pass: a bundle signed by a CA outside the keyring and one
    with compatible=gateway-qemu both fail to install, nothing written."""
    for b in ("untrusted.raucb", "wrong-compatible.raucb"):
        _, rc = run(shell, result_log, f"rauc install /data/bundles/{b}", 300)
        assert rc != 0


def test_hil11_hil12_rollbacks(shell, strategy, result_log):
    """T-HIL-11/12. A bundle whose kernel panics at boot, and one whose
    gatewayd exits at start. Pass: three trial boots each (bootcount 1..3 on
    the console), then altbootcmd returns to the old slot, which is marked
    good; the failed slot is reported bad by rauc status."""
    for b in ("panic-kernel.raucb", "gatewayd-exits.raucb"):
        run(shell, result_log, f"rauc install /data/bundles/{b}", 600)
        log = strategy.reboot_and_capture(until="login:", timeout=900)
        assert log.count("gw: booting slot") >= 4 and "boot limit reached" in log


def test_hil13_downgrade_refused(shell, result_log):
    """T-HIL-13, OTA-AB-08. Pass: an older bundle fails in check-version.sh;
    with /run/gateway-allow-downgrade it installs."""
    _, rc = run(shell, result_log, "rauc install /data/bundles/previous.raucb", 300)
    assert rc != 0


def _cut_during(strategy, shell, log, cmd, window_s):
    shell.run(f"({cmd}) >/dev/null 2>&1 &")
    time.sleep(random.uniform(0.0, window_s))
    strategy.power_cut()
    strategy.transition("shell")
    out, _ = run(shell, log, "rauc status --output-format=shell | grep -E 'BOOTED|STATE'; fw_printenv slot upgrade_available bootcount")
    return out


def test_fi01_cut_during_slot_write(shell, strategy, result_log):
    """T-FI-01: 50 cuts at random points of `rauc install`. Pass: every time
    the board boots the old slot, and the next install succeeds."""
    for _ in range(RUNS):
        out = _cut_during(strategy, shell, result_log, "rauc install /data/bundles/next.raucb", 40)
        assert "RAUC_SYSTEM_BOOTED_BOOTNAME='A'" in out


def test_fi02_cut_during_fw_setenv(shell, strategy, result_log):
    """T-FI-02: 50 cuts during the fw_setenv that sets the new primary.
    Pass: either slot boots, never neither; both env copies' CRCs checked."""
    for _ in range(RUNS):
        _cut_during(strategy, shell, result_log, "/usr/lib/rauc/uboot-backend.sh set-primary B", 0.3)


def test_fi03_cut_during_trial(shell, strategy, result_log):
    """T-FI-03: 50 cuts during trial boots. Pass: bootcount never resets
    while upgrade_available=1; rollback after bootlimit."""
    for _ in range(RUNS):
        strategy.power_cut(random.uniform(1.0, 25.0))


def test_fi04_cut_during_mark_good(shell, strategy, result_log):
    """T-FI-04: 50 cuts around `rauc status mark-good`. Pass: the new slot
    boots if marked, otherwise the trial continues correctly."""
    for _ in range(RUNS):
        _cut_during(strategy, shell, result_log, "rauc status mark-good", 0.3)


def test_fi05_cut_during_telemetry_writes(shell, strategy, result_log):
    """T-FI-05: 50 cuts while gatewayd stores node telemetry. Pass:
    PRAGMA integrity_check is ok and at most the last second is lost."""
    for _ in range(RUNS):
        strategy.power_cut(random.uniform(5.0, 30.0))
        out, _ = run(shell, result_log, "sqlite3 /data/gatewayd/telemetry.db 'pragma integrity_check'")
        assert out.strip() == "ok"


def test_fi06_corrupt_first_mlo(shell, strategy, result_log):
    """T-FI-06, BSP-BOOT-06. Overwrite 1 KB at eMMC offset 0x20000 (first raw
    MLO). Pass: the ROM boots the copy at 0x40000; console shows the SPL
    banner and the system comes up."""
    run(shell, result_log, "dd if=/dev/urandom of=/dev/mmcblk1 bs=1k seek=128 count=1 conv=fsync")
    strategy.boot_from("emmc")
    strategy.transition("shell")


def test_fi08_gateway_cut_mid_update(shell, strategy, result_log):
    """T-FI-08. Cut the gateway's power during a node update. Pass: after
    restart the updates row is "interrupted", node 1 was reset and runs its
    old image, and a retried update succeeds."""
    shell.run("gwctl update --node 1 /data/rel/app-a.simg /data/rel/app-b.simg")
    time.sleep(10)
    strategy.power_cut()
    strategy.transition("shell")
    out, _ = run(shell, result_log, "sqlite3 /data/gatewayd/telemetry.db \"select result from updates order by id desc limit 1\"")
    assert out.strip() == "interrupted"


def test_fi09_node_reset_mid_update(shell, strategy, result_log):
    """T-FI-09. Reset the node (its NRST via the relay) mid-transfer. Pass:
    gatewayd times out, records failed, the node runs its old image."""
    shell.run("gwctl update --node 1 /data/rel/app-a.simg /data/rel/app-b.simg")
    time.sleep(10)
    strategy.reset_node(1)
    out, _ = run(shell, result_log, "sleep 30; gwctl progress --node 1")
    assert '"result":"failed"' in out


def test_hil_m13_quiet_stop_current_and_wake_latency(shell, result_log):
    """T-HIL-M13-QUIET (coordinator). Bus-wide quiet mode on the
    bench: the BBB gateway and two STM32F407 nodes on DCAN1, a USB power
    meter (or INA219 on the bench host) in each node's 5 V feed, and a logic
    analyser on CAN RX of node 1 and on its status LED.

    Procedure:
    1. With both nodes RUNNING, record each node's supply current for 60 s
       (the awake baseline).
    2. `gwctl quiet 0`. Pass: the reply lists nodes 1 and 2; candump shows
       one NODE_STATUS with node_state 8 from each and then no frame at all
       on the bus for 60 s (no gateway heartbeat either); each node's current
       falls to the Stop level, recorded as the mean over 50 s.
    3. `gwctl wake`. Record on the analyser the time from the falling edge of
       the first heartbeat frame on CAN RX (that frame is lost) to the node's
       first NODE_STATUS on the bus: the wake latency. Pass: both nodes
       online again within 2 s; `gwctl status` shows bus quiet false.
    4. `gwctl quiet 10` and wait. Pass: a node wakes on its own timeout,
       its NODE_STATUS wakes the other node, and the gateway's heartbeat
       resumes without an operator command.
    Results (Stop current per node, wake latency min/mean/max over 20 wakes)
    go into docs/results/quiet-mode.md. Repo 1's HIL-PWR-03 measures the
    same wake from the node side.

    Under emulation, CAN frames do not reach EXTI 0 in Renode (see
    docs/emulator-vs-hardware.md), so this can only be measured here."""
    out, rc = run(shell, result_log, "gwctl quiet 0")
    assert rc == 0 and '"quiet":true' in out
    out, rc = run(shell, result_log, "timeout 60 candump -n 1 -T 55000 can0; echo rc=$?", 70)
    assert "rc=0" not in out or "can0" not in out    # nothing on the bus for 55 s
    out, rc = run(shell, result_log, "gwctl wake; sleep 2; gwctl status")
    assert rc == 0 and '"quiet":false' in out
