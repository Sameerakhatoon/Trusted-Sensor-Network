# SPDX-License-Identifier: Apache-2.0
"""Hardware-in-the-loop fixtures (labgrid, spec 7.2 T-HIL, M14).

Run on the bench with:
    GW_HIL=1 pytest -p labgrid.pytestplugin --lg-env test/hil/labgrid/bench.yaml test/hil
Every test here is marked ``hil``; without GW_HIL=1 the shared conftest
skips them with the reason "pending hardware". Each test writes its log to
test/results/<date>/<test-id>.log, which is committed for the release.
"""
import datetime
import pathlib

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]


HERE = pathlib.Path(__file__).parent


def pytest_collection_modifyitems(items):
    # conftest hooks see the whole session: mark only this directory
    for item in items:
        if HERE in pathlib.Path(item.fspath).parents:
            item.add_marker(pytest.mark.hil)


@pytest.fixture
def result_log(request):
    d = REPO / "test/results" / datetime.date.today().isoformat()
    d.mkdir(parents=True, exist_ok=True)
    tid = request.node.name.split("_")[1].upper().replace("HIL", "T-HIL-").replace("FI", "T-FI-")
    f = open(d / f"{tid}.log", "a")
    yield f
    f.close()


@pytest.fixture
def target(request):
    lg = pytest.importorskip("labgrid")
    env = request.config.getoption("lg_env", default=None)
    if not env:
        pytest.skip("pending hardware: no labgrid environment (--lg-env)")
    return request.getfixturevalue("target")


@pytest.fixture
def strategy(target):
    return target.get_driver("GatewayStrategy")


@pytest.fixture
def shell(strategy):
    strategy.transition("shell")
    return strategy.target.get_driver("ShellDriver")


def run(shell, log, cmd, timeout=60):
    out, err, rc = shell.run(cmd, timeout=timeout)
    log.write(f"$ {cmd}\n" + "\n".join(out + err) + f"\n[rc={rc}]\n")
    return "\n".join(out), rc
