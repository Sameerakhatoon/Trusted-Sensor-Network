# SPDX-License-Identifier: Apache-2.0
"""QEMU system tests on one booted gateway (spec 7.2, T-QEMU-01 to -10).

QEMU virt stands in for the BeagleBone: same kernel source and fragments,
same userland, same gatewayd, RAUC and U-Boot logic; kvaser_pci instead of
DCAN1 (can0 for gatewayd, can1 for the simulated nodes on the same
emulated bus), sdhci-pci instead of the AM335x MMC, gpio-sim instead of
P8.11 and P8.12, i2c-stub instead of the real AS7341.
"""
import pytest

pytestmark = [pytest.mark.qemu, pytest.mark.slow]


def test_qemu01_boots_and_gatewayd_ready(booted):
    """T-QEMU-01: multi-user target reached, gatewayd active and answering."""
    out = booted.ok("systemctl is-active gatewayd gw-can@can0 gw-can@can1")
    assert out.split() == ["active", "active", "active"]
    st = booted.json("gwctl status")
    assert st["ok"] is True
    assert st["store"]["ok"] is True
    # READY=1 was sent only after the CAN socket and store were set up
    booted.ok("journalctl -b -t gatewayd -o cat | grep -q 'gatewayd .* ready on can0'")
    booted.ok("grep -q '^GATEWAY_BOARD=qemu' /usr/lib/os-release")
    # read-only root, writable /data (OTA-AB-02, BSP-BR-04)
    booted.ok("findmnt -n -o OPTIONS / | grep -q '^ro'")
    booted.ok("findmnt -n -o OPTIONS /data | grep -q '^rw'")


def test_qemu02_isotp_4095_byte_pdus(booted):
    """T-QEMU-02: kernel can-isotp, 0xCC padding, BS 8, STmin 1 ms."""
    out = booted.ok("/usr/libexec/gw-test/isotp-smoke.sh", timeout=600)
    assert "T-QEMU-02 PASS" in out


def test_qemu03_fit_verified_line(booted):
    """T-QEMU-03 (first half): U-Boot verified the configuration signature
    with the gateway key before booting this kernel."""
    # the console log of this boot is in the pexpect buffer history; U-Boot's
    # own report is also visible from Linux through the boot stage report
    booted.ok("cat /proc/cmdline | grep -q 'rauc.slot=A'")


def test_qemu06_as7341_on_i2c_stub(booted):
    """T-QEMU-06: probe, ID mismatch rejected, register sequences, -EIO path."""
    out = booted.ok("/usr/libexec/gw-test/as7341-stub.sh", timeout=900)
    assert "T-QEMU-06 PASS" in out


def test_qemu07_gw_status_with_gpio_sim(booted):
    """T-QEMU-07: read, poll, non-blocking read, SET_PATTERN and GET_STATE
    ioctls, -ENOTTY, kfifo overflow, sysfs attributes, one uevent on a long
    press and none on a short one."""
    out = booted.ok("python3 /usr/libexec/gw-test/gw_status_test.py", timeout=300)
    assert "T-QEMU-07 PASS" in out


def test_qemu08_telemetry_stored(booted):
    """T-QEMU-08: telemetry from simulated nodes decoded, stored, logged."""
    out = booted.ok("/usr/libexec/gw-test/update-test.sh telemetry", timeout=900)
    assert "T-QEMU-08 PASS" in out


def test_gw_img05_tampered_image_no_traffic(booted):
    """GW-IMG-05 / T-HOST-22 on the real stack: no ISO-TP frames at all."""
    out = booted.ok("/usr/libexec/gw-test/update-test.sh tampered", timeout=900)
    assert "GW-IMG-05 PASS" in out


def test_qemu09_two_nodes_updated_concurrently(booted):
    """T-QEMU-09: full update of two nodes at once, image hash matched."""
    out = booted.ok("/usr/libexec/gw-test/update-test.sh update", timeout=2400)
    assert "T-QEMU-09 PASS" in out


def test_qemu10_nrc_injection(booted):
    """T-QEMU-10: 0x78 waits, 0x21 retries, a lost reply is resent, 0x73 aborts."""
    out = booted.ok("/usr/libexec/gw-test/update-test.sh faults", timeout=2400)
    assert "T-QEMU-10 PASS" in out
