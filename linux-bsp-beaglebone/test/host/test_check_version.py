# SPDX-License-Identifier: Apache-2.0
"""OTA-AB-08: the RAUC pre-install hook refuses downgrades (host part of T-HIL-13)."""
import os
import pathlib
import subprocess

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]
HOOK = REPO / "br2-external/board/common/rootfs-overlay/usr/lib/rauc/check-version.sh"


def run(tmp_path, running, bundle, allow=False):
    osr = tmp_path / "os-release"
    osr.write_text(f'NAME=Buildroot\nVERSION_ID={running}\n')
    flag = tmp_path / "allow"
    if allow:
        flag.write_text("")
    e = dict(os.environ, OS_RELEASE=str(osr), ALLOW_FLAG=str(flag))
    if bundle is not None:
        e["RAUC_MF_VERSION"] = bundle
    return subprocess.run(["sh", str(HOOK)], env=e, capture_output=True, text=True).returncode


@pytest.mark.parametrize("running,bundle,ok", [
    ("0.3.0", "0.4.0", True),
    ("0.3.0", "0.3.0", True),           # reinstall of the same version
    ("0.3.0", "0.2.9", False),
    ("0.10.0", "0.9.0", False),         # numeric, not lexical
    ("0.3.0-4-gabcdef1", "0.3.0-5-g1234567", True),
    ("0.3.0-5-g1234567", "0.3.0-4-gabcdef1", False),
    ("v0.3.0", "0.3.1", True),
    ("0.3.0-dirty", "0.3.0", True),
    # before the first tag, post-build.sh writes 0.0.0-<commits>-g<hash>; bare
    # hashes (the old fallback) could not be ordered at all
    ("0.0.0", "0.0.0", True),
    ("0.0.0", "0.0.0", False),
    ("0.0.0", "0.1.0", True),
])
def test_version_order(tmp_path, running, bundle, ok):
    assert (run(tmp_path, running, bundle) == 0) is ok


def test_downgrade_with_flag(tmp_path):
    assert run(tmp_path, "0.3.0", "0.2.0", allow=True) == 0


def test_missing_version_refused(tmp_path):
    assert run(tmp_path, "0.3.0", None) != 0


def test_version_read_from_manifest(tmp_path):
    """RAUC 1.15 gives system handlers RAUC_BUNDLE_MOUNT_POINT, not
    RAUC_MF_VERSION: the hook reads the mounted manifest."""
    mnt = tmp_path / "bundle"
    mnt.mkdir()
    (mnt / "manifest.raucm").write_text("[update]\ncompatible=gateway-bbb\nversion=0.2.0\n\n[bundle]\nformat=verity\n")
    osr = tmp_path / "os-release"
    osr.write_text("VERSION_ID=0.3.0\n")
    e = dict(os.environ, OS_RELEASE=str(osr), ALLOW_FLAG=str(tmp_path / "none"),
             RAUC_BUNDLE_MOUNT_POINT=str(mnt))
    e.pop("RAUC_MF_VERSION", None)
    r = subprocess.run(["sh", str(HOOK)], env=e, capture_output=True, text=True)
    assert r.returncode != 0 and "refusing downgrade from 0.3.0 to 0.2.0" in r.stderr
