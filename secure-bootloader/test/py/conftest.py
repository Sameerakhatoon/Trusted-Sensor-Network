# SPDX-License-Identifier: Apache-2.0
"""Shared fixtures for the Python tests.

Markers:
  hil           needs the bench (STM32F407 board, adapters): skipped as "pending hardware"
  pending_vcan  needs a kernel with vcan and can-isotp: skipped as "pending vcan"
"""

from __future__ import annotations

import ctypes
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "tsnsign"))
KEYS = ROOT / "keys" / "dev"
VEC = ROOT / "test" / "vectors"


def pytest_configure(config: pytest.Config) -> None:
    config.addinivalue_line("markers", "hil: needs the hardware bench")
    config.addinivalue_line("markers", "pending_vcan: needs vcan and can-isotp")


def pytest_collection_modifyitems(config: pytest.Config, items: list[pytest.Item]) -> None:
    if os.environ.get("TSN_HIL") != "1":
        skip = pytest.mark.skip(reason="pending hardware")
        for it in items:
            if "hil" in it.keywords:
                it.add_marker(skip)
    if not Path("/sys/module/vcan").exists():
        skip = pytest.mark.skip(reason="pending vcan")
        for it in items:
            if "pending_vcan" in it.keywords:
                it.add_marker(skip)


@pytest.fixture(scope="session")
def roots() -> list[bytes]:
    return [bytes.fromhex(r) for r in json.loads((KEYS / "roots.json").read_text())["roots"]]


@pytest.fixture(scope="session")
def hostlib() -> ctypes.CDLL:
    lib = ROOT / "build" / "host" / "test" / "libtsn_host.so"
    if not lib.exists():
        subprocess.run(["cmake", "--preset", "host-test"], cwd=ROOT, check=True,
                       stdout=subprocess.DEVNULL)
        subprocess.run(["cmake", "--build", "--preset", "host-test", "--target", "tsn_host"],
                       cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    h = ctypes.CDLL(str(lib))
    h.tsn_host_crc32.restype = ctypes.c_uint32
    h.tsn_host_verify.restype = ctypes.c_int
    return h


def tsnsign(*args: str, cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    env = dict(os.environ, PYTHONPATH=str(ROOT / "tools" / "tsnsign"))
    return subprocess.run([sys.executable, "-m", "tsnsign", *args], cwd=cwd, env=env,
                          capture_output=True, text=True)


def have(tool: str) -> bool:
    return shutil.which(tool) is not None
