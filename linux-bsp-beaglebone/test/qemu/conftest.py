# SPDX-License-Identifier: Apache-2.0
import os
import pathlib
import sys

import pytest

sys.path.insert(0, str(pathlib.Path(__file__).parent))
from gwqemu import Gateway, copy_sd  # noqa: E402

IMAGES = pathlib.Path(os.environ.get(
    "GW_QEMU_IMAGES", os.path.expanduser("~/bsp-build/out/qemu_arm_gateway/images")))
LOGS = pathlib.Path(os.environ.get("GW_TEST_LOGS", os.path.expanduser("~/bsp-build/test-logs")))


@pytest.fixture(scope="module")
def booted(tmp_path_factory, request):
    """One gateway booted on its own copy of the SD card, shared by a module."""
    LOGS.mkdir(parents=True, exist_ok=True)
    sd = copy_sd(IMAGES, tmp_path_factory.mktemp("sd") / "sdcard.img")
    gw = Gateway(IMAGES, sd, log=LOGS / (request.module.__name__ + ".console.log"))
    gw.start()
    gw.wait_login()
    yield gw
    gw.stop()


@pytest.fixture
def fresh_sd(tmp_path):
    return copy_sd(IMAGES, tmp_path / "sdcard.img")


@pytest.fixture
def images():
    return IMAGES


@pytest.fixture
def logdir():
    LOGS.mkdir(parents=True, exist_ok=True)
    return LOGS
