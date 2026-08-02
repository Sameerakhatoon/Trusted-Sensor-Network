# SPDX-License-Identifier: Apache-2.0
"""The scripts gw-test-tools installs on the QEMU and debug images
(test/guest) compile, and T-HIL-27's stress script fails cleanly, not with
a traceback, where there is no gw-status device."""
import os
import pathlib
import py_compile
import subprocess
import sys

import pytest

GUEST = pathlib.Path(__file__).resolve().parents[1] / "guest"


@pytest.mark.parametrize("script", sorted(p.name for p in GUEST.glob("*.py")))
def test_compiles(tmp_path, script):
    py_compile.compile(str(GUEST / script), cfile=str(tmp_path / "x.pyc"), doraise=True)


@pytest.mark.skipif(os.path.exists("/dev/gw-status"), reason="a real gw-status device")
def test_stress_without_device_fails_cleanly():
    r = subprocess.run([sys.executable, str(GUEST / "gw_status_stress.py"), "3"],
                       capture_output=True, text=True, timeout=30)
    assert r.returncode == 1
    assert "gw_status_stress FAIL at cycle 0" in r.stdout
    assert "Traceback" not in r.stderr
