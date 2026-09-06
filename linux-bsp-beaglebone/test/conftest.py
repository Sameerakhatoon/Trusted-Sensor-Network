# SPDX-License-Identifier: Apache-2.0
"""Shared pytest setup.

Hardware tests (marker ``hil``) are written now with their procedure and pass
criteria and are skipped with the reason "pending hardware" until the bench
exists; set GW_HIL=1 (and the labgrid environment) to run them. Tests that
need host vcan are skipped with "pending vcan" until the WSL kernel has the
vcan and can-isotp modules. QEMU tests need a built image in $GW_QEMU_IMAGES
(default ~/bsp-build/out/qemu_arm_gateway/images).
"""
import os
import pathlib
import subprocess

import pytest

REPO = pathlib.Path(__file__).resolve().parents[1]
QEMU_IMAGES = pathlib.Path(os.environ.get(
    "GW_QEMU_IMAGES", os.path.expanduser("~/bsp-build/out/qemu_arm_gateway/images")))


def vcan_available():
    try:
        out = subprocess.run(["ip", "-br", "link", "show", "type", "vcan"],
                             capture_output=True, text=True, check=False).stdout
        return "vcan" in out and pathlib.Path("/sys/module/can_isotp").exists()
    except OSError:
        return False


def pytest_collection_modifyitems(config, items):
    hil = os.environ.get("GW_HIL") == "1"
    have_vcan = vcan_available()
    have_qemu = (QEMU_IMAGES / "sdcard.img").exists() and (QEMU_IMAGES / "u-boot.bin").exists()
    for item in items:
        if "hil" in item.keywords and not hil:
            item.add_marker(pytest.mark.skip(reason="pending hardware"))
        if "vcan" in item.keywords and not have_vcan:
            item.add_marker(pytest.mark.skip(reason="pending vcan"))
        if "qemu" in item.keywords and not have_qemu:
            item.add_marker(pytest.mark.skip(reason="no QEMU image built"))


@pytest.fixture
def repo():
    return REPO
