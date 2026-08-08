# SPDX-License-Identifier: Apache-2.0
"""The watchdog and the Ethernet PHY on the BeagleBone Black: rows 10 and 14
of docs/emulator-vs-hardware.md, which QEMU cannot show (virt has no
watchdog; virtio-net has no PHY, link or burnt-in MAC). Pending hardware."""
import re
import time

from conftest import run


def test_hil44_watchdog_owned_by_systemd(strategy, shell, result_log):
    """T-HIL-44 (row 10). Pass: U-Boot starts WDT1 at boot
    (CONFIG_WATCHDOG_AUTOSTART, its "WDT: Started" line on the console);
    /dev/watchdog0 is omap_wdt, active, and systemd owns it with
    RuntimeWatchdogSec=30 (system.conf.d/watchdog.conf)."""
    log = strategy.capture_boot()
    assert re.search(r"WDT:\s+Started \S*wdt", log), log[:3000]
    out, _ = run(shell, result_log, "cat /sys/class/watchdog/watchdog0/identity "
                 "/sys/class/watchdog/watchdog0/state /sys/class/watchdog/watchdog0/timeout; "
                 "systemctl show -p RuntimeWatchdogUSec --value")
    ident, state, timeout, runtime = out.splitlines()[:4]
    assert "OMAP" in ident and state.strip() == "active"
    assert int(timeout) == 30
    assert runtime.strip() == "30s"


def test_hil44_watchdog_resets_a_hung_system(strategy, shell, result_log):
    """T-HIL-44 (row 10). systemd stops kicking the watchdog (its runtime
    watchdog set to 0 over D-Bus; CONFIG_WATCHDOG_NOWAYOUT keeps WDT1
    running after the device is closed), which is what a hung PID 1 looks
    like to the hardware. Pass: with no power action the board resets
    within the 30 s timeout plus a margin, and boots to a login again."""
    run(shell, result_log, "busctl set-property org.freedesktop.systemd1 "
        "/org/freedesktop/systemd1 org.freedesktop.systemd1.Manager "
        "RuntimeWatchdogUSec t 0")
    waited, log = strategy.wait_reset_and_capture(timeout=90)
    result_log.write(f"reset {waited:.1f} s after the watchdog was left alone\n")
    assert waited <= 45, waited
    out, _ = run(shell, result_log, "systemctl show -p RuntimeWatchdogUSec --value")
    assert out.strip() == "30s"


def _link(shell, log):
    out, _ = run(shell, log, "cat /sys/class/net/eth0/carrier /sys/class/net/eth0/speed "
                 "/sys/class/net/eth0/duplex 2>/dev/null")
    return out.split()


def test_hil45_ethernet_phy_and_mac(strategy, shell, result_log):
    """T-HIL-45 (row 14). Pass: eth0 is the cpsw MAC with a PHY bound
    (the BBB's LAN8710A, driver "SMSC LAN8710/LAN8720"), the link is up at
    100 Mb/s full duplex, and the MAC address is a global unicast address
    (from the AM335x eFuse, not a random locally administered one) that is
    the same after a power cycle."""
    out, _ = run(shell, result_log, "basename $(readlink /sys/class/net/eth0/device/driver); "
                 "basename \"$(readlink /sys/class/net/eth0/phydev/driver)\"; "
                 "cat /sys/class/net/eth0/address")
    driver, phy_driver, mac = out.splitlines()[:3]
    assert "cpsw" in driver, driver
    assert "LAN8710" in phy_driver or "smsc" in phy_driver.lower(), phy_driver
    assert _link(shell, result_log) == ["1", "100", "full"]
    first = int(mac.split(":")[0], 16)
    assert not first & 0x01 and not first & 0x02, f"{mac} is multicast or locally administered"
    strategy.capture_boot()
    out, _ = run(shell, result_log, "cat /sys/class/net/eth0/address")
    assert out.strip() == mac.strip()


def test_hil45_ethernet_link_loss(strategy, shell, result_log):
    """T-HIL-45 (row 14). The relay opens the cable's pairs for 5 s. Pass:
    the kernel reports the link down (carrier 0) within 2 s, and after the
    pairs close the link is back at 100/full within 5 s and eth0 has its
    IPv4 address again within 30 s (DHCP, BR2_SYSTEM_DHCP)."""
    strategy.set_ethernet_link(False)
    try:
        time.sleep(2)
        assert _link(shell, result_log)[:1] == ["0"]
        time.sleep(3)
    finally:
        strategy.set_ethernet_link(True)
    time.sleep(5)
    assert _link(shell, result_log) == ["1", "100", "full"]
    out, _ = run(shell, result_log, "for i in $(seq 30); do ip -4 -o addr show eth0 | "
                 "grep -q inet && break; sleep 1; done; ip -4 -o addr show eth0", 60)
    assert " inet " in out
    out, _ = run(shell, result_log, "dmesg | grep -E 'eth0: Link is (Down|Up)' | tail -2")
    assert "Link is Down" in out and "Link is Up" in out
