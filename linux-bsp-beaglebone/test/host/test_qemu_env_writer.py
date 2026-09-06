# SPDX-License-Identifier: Apache-2.0
"""The offline U-Boot environment writer T-FI-04 uses to start every run from
a fresh trial (test/qemu/test_ab_update.py write_env), against the reader
the QEMU tests already trust (gwqemu.read_env and active_env)."""
import pathlib
import struct
import sys
import zlib

import pytest

QEMU_DIR = pathlib.Path(__file__).resolve().parents[1] / "qemu"
pytest.importorskip("pexpect")
sys.path.insert(0, str(QEMU_DIR))
import gwqemu  # noqa: E402
from test_ab_update import write_env  # noqa: E402


def make_img(path, copies):
    """copies: [(flag, dict) or None] for the two environment offsets"""
    img = bytearray(gwqemu.ENV_OFF[1] + gwqemu.ENV_SIZE + 4096)
    for off, c in zip(gwqemu.ENV_OFF, copies):
        if c is None:
            continue
        flag, env = c
        data = b"".join(f"{k}={v}".encode() + b"\0" for k, v in env.items()) + b"\0"
        data = data.ljust(gwqemu.ENV_SIZE - 5, b"\0")
        img[off:off + gwqemu.ENV_SIZE] = struct.pack("<IB", zlib.crc32(data), flag) + data
    path.write_bytes(bytes(img))
    return path


BASE = {"slot": "B", "upgrade_available": "0", "bootcount": "0", "bootlimit": "3"}


def test_writes_the_inactive_copy_with_the_next_flag(tmp_path):
    img = make_img(tmp_path / "sd.img", [(7, BASE), (6, dict(BASE, slot="A"))])
    write_env(img, slot="B", upgrade_available=1, bootcount=0)
    (va, fa, ea), (vb, fb, eb) = gwqemu.read_env(img)
    assert va and vb
    assert (fa, ea) == (7, BASE)                 # the active copy is untouched
    assert fb == 8 and eb == dict(BASE, upgrade_available="1")
    assert gwqemu.active_env(img)["upgrade_available"] == "1"


def test_flag_wraps_and_alternates(tmp_path):
    img = make_img(tmp_path / "sd.img", [(255, BASE), (254, BASE)])
    write_env(img, bootcount=2)
    assert gwqemu.read_env(img)[1][1] == 0
    assert gwqemu.active_env(img)["bootcount"] == "2"
    write_env(img, bootcount=3)
    assert gwqemu.read_env(img)[0][1] == 1
    assert gwqemu.active_env(img)["bootcount"] == "3"


def test_replaces_an_invalid_copy(tmp_path):
    img = make_img(tmp_path / "sd.img", [None, (3, BASE)])
    write_env(img, slot="A")
    (va, fa, ea), _ = gwqemu.read_env(img)
    assert va and fa == 4 and ea["slot"] == "A"
    assert gwqemu.active_env(img)["slot"] == "A"
