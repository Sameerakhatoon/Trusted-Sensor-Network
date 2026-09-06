# SPDX-License-Identifier: Apache-2.0
"""M14e: labgrid driving the QEMU gateway with the bench's strategy, so the
HIL suite's machinery runs before the board exists.

    cp ~/bsp-build/out/qemu_arm_gateway/images/sdcard.img /tmp/gw-lg.img
    LG_SD=/tmp/gw-lg.img \
    LG_IMAGES=~/bsp-build/out/qemu_arm_gateway/images \
    pytest -p labgrid.pytestplugin --lg-env test/hil/labgrid/qemu.yaml \
        --lg-log ~/bsp-build/test-logs/labgrid -m slow test/labgrid

labgrid substitutes only BASE and LG_* into the environment file, so the SD
image and images directory are passed as LG_SD and LG_IMAGES. pytest.ini
keeps the labgrid plugin off and deselects slow tests, hence -p and -m.
"""
import pytest

pytestmark = [pytest.mark.qemu, pytest.mark.slow]


@pytest.fixture
def strategy(target):
    return target.get_driver("GatewayStrategy")


def test_lg01_boot_to_shell(strategy):
    strategy.transition("shell")
    out, _, rc = strategy.shell.run("gwctl status")
    assert rc == 0 and '"ok":true' in "".join(out)


def test_lg02_power_cut_and_reboot(strategy):
    strategy.transition("shell")
    strategy.shell.run("echo before > /data/lg-marker; sync")
    strategy.power_cut()
    strategy.transition("shell")
    out, _, rc = strategy.shell.run("cat /data/lg-marker; fw_printenv slot")
    assert rc == 0 and "before" in out and "slot=A" in out
