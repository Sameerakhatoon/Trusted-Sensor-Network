# SPDX-License-Identifier: Apache-2.0
"""tools/rt-bench/load-profile.sh: the IIO part of the RT-LAT-03 load must
not fight gatewayd for the AS7341 buffer (an IIO buffer has one reader)."""
import os
import pathlib
import subprocess

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]
SCRIPT = REPO / "tools/rt-bench/load-profile.sh"


@pytest.fixture
def bench(tmp_path):
    bin_ = tmp_path / "bin"
    bin_.mkdir()
    calls = tmp_path / "calls"
    fakes = {
        "stress-ng": "exec sleep 30",
        "hackbench": "exec sleep 30",
        "dd": "exec sleep 30",
        "pkill": "exit 0",
        # GATEWAYD_ACTIVE selects what systemctl is-active answers
        "systemctl": '[ "$GATEWAYD_ACTIVE" = 1 ]',
        "cat": f'echo "cat $*" >> {calls}; case "$1" in */dev/*) exec sleep 30;; esac; '
               'exec /bin/cat "$@"',
    }
    for name, body in fakes.items():
        f = bin_ / name
        f.write_text(f"#!/bin/sh\n{body}\n")
        f.chmod(0o755)
    iio = tmp_path / "sys/bus/iio/devices"
    for i, name in enumerate(("other", "as7341")):
        d = iio / f"iio:device{i}"
        (d / "buffer").mkdir(parents=True)
        (d / "name").write_text(name + "\n")
        (d / "buffer/enable").write_text("0\n")
    dev = tmp_path / "dev"
    dev.mkdir()

    def run(cmd, active):
        env = dict(os.environ, PATH=f"{bin_}:{os.environ['PATH']}",
                   PIDFILE=str(tmp_path / "pids"), RT_DATA=str(tmp_path / "rt"),
                   IIO_DEVICES=str(iio), DEV_DIR=str(dev), GATEWAYD_ACTIVE=str(active))
        r = subprocess.run(["sh", str(SCRIPT), cmd], env=env, capture_output=True,
                           text=True, timeout=30)
        assert r.returncode == 0, r.stderr
        return r.stdout

    run.calls = lambda: calls.read_text() if calls.exists() else ""
    run.pids = tmp_path / "pids"
    yield run
    if run.pids.exists():
        run("stop", 0)


def test_gatewayd_keeps_the_buffer(bench):
    out = bench("start", 1)
    assert "gatewayd holds the AS7341 buffer" in out
    assert "load started: 3 jobs" in out
    assert "/dev/iio" not in bench.calls()
    bench("stop", 1)
    assert not bench.pids.exists()


def test_without_gatewayd_the_script_reads_the_as7341_buffer(bench):
    out = bench("start", 0)
    assert "load started: 4 jobs" in out
    # the AS7341 device, found by name, not iio:device0
    assert "reading" in out and out.split("reading ")[1].split()[0].endswith("/dev/iio:device1")
    bench("stop", 0)
