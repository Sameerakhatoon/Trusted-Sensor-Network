# SPDX-License-Identifier: Apache-2.0
"""tools/rt-bench/run-latency.sh on the host, with a stub cyclictest.

The script runs under set -e. On QEMU virt (no cpufreq) a failing read of
the governor ended it before cyclictest ran, and the RT smoke test saw exit
1 with no output. The host here has no cpufreq either, so it shows the same
path; the script must still produce every result file and exit 0.
"""
import os
import pathlib
import shutil
import subprocess

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]
SCRIPT = REPO / "tools/rt-bench/run-latency.sh"

HIST = """# Histogram
000000 000000
# Total: 000001000
# Min Latencies: 00012
# Avg Latencies: 00020
# Max Latencies: 00085
# Histogram Overflows: 00000
"""


def shells():
    out = []
    for name in ("dash", "bash", "busybox"):
        path = shutil.which(name)
        if path:
            out.append([path, "sh"] if name == "busybox" else [path])
    return out


@pytest.fixture
def stub_path(tmp_path):
    bindir = tmp_path / "bin"
    bindir.mkdir()
    stub = bindir / "cyclictest"
    stub.write_text("#!/bin/sh\ncat <<'EOF'\n" + HIST + "EOF\n")
    stub.chmod(0o755)
    calls = tmp_path / "load-calls"
    lp = bindir / "load-profile.sh"
    lp.write_text(f"#!/bin/sh\necho \"$1\" >>{calls}\n")
    lp.chmod(0o755)
    return bindir, calls


@pytest.mark.parametrize("sh", shells(), ids=lambda s: os.path.basename(s[0]))
@pytest.mark.parametrize("load", ["idle", "load"])
def test_run_latency_completes(sh, load, stub_path, tmp_path):
    bindir, calls = stub_path
    outdir = tmp_path / "rt"
    env = dict(os.environ, PATH=f"{bindir}:{os.environ['PATH']}", RT_OUT_DIR=str(outdir))
    r = subprocess.run(sh + [str(SCRIPT), load, "1"], env=env, capture_output=True, text=True,
                       timeout=60)
    assert r.returncode == 0, (r.returncode, r.stdout, r.stderr)
    assert "results in" in r.stdout, r.stdout
    (run,) = list(outdir.iterdir())
    assert f"-{load}-" in run.name
    assert "Max Latencies: 00085" in (run / "summary.txt").read_text()
    system = (run / "system.txt").read_text()
    assert "governor:" in system, system
    if not pathlib.Path("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor").exists():
        assert "governor: none (no cpufreq)" in system, system
    started = calls.read_text().split() if calls.exists() else []
    assert started == (["start", "stop"] if load == "load" else []), started
