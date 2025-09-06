# SPDX-License-Identifier: Apache-2.0
"""Fixtures for the hardware-in-the-loop suite (spec section 7.4).

Every test here is skipped with the reason "pending hardware" unless the
environment variable BM_HIL=1 is set. With BM_HIL=1 the run writes
tests/hil/logs/<date>-<git describe>/ (JUnit XML, protocol transcripts,
decoded logs, captures and measurements). See tests/hil/README.md.
"""
import os
import pathlib

import pytest

import benchlib
from benchlib import SKIP_REASON

MARKERS = {
    "hil": "hardware-in-the-loop test (needs the board; skipped unless BM_HIL=1)",
    "la": "needs the logic analyzer (fx2lafw, sigrok-cli)",
    "fi": "fault-injection test (spec section 7.6)",
    "power": "current or supply measurement (meter on JP1, or a bench supply)",
    "can2": "needs a second node on the CAN bus (BM_PORT_PEER)",
    "image": "image(name): flash a named firmware image from benchlib.IMAGES for this test",
}


@pytest.hookimpl(tryfirst=True)
def pytest_configure(config):
    for name, text in MARKERS.items():
        config.addinivalue_line("markers", f"{name}: {text}")
    if not benchlib.hil_enabled():
        return
    logdir = pathlib.Path(benchlib.env("BM_HIL_LOGDIR", str(benchlib.default_logdir())))
    logdir.mkdir(parents=True, exist_ok=True)
    config._bm_logdir = logdir
    if not getattr(config.option, "xmlpath", None):
        config.option.xmlpath = str(logdir / "junit.xml")


def pytest_collection_modifyitems(config, items):
    here = pathlib.Path(__file__).parent
    skip = pytest.mark.skip(reason=SKIP_REASON)
    for item in items:
        if here in pathlib.Path(item.path).parents:
            item.add_marker(pytest.mark.hil)
            if not benchlib.hil_enabled():
                item.add_marker(skip)


# ---------------------------------------------------------------------------
# Session-level bench state


@pytest.fixture(scope="session")
def logdir(pytestconfig):
    return pytestconfig._bm_logdir


@pytest.fixture(scope="session")
def bench_state():
    """Shared across tests: flashed images and unexpected crashes seen."""
    return {"flashed": {}, "unexpected_crashes": [], "tests_checked": 0}


@pytest.fixture
def rec(request, logdir):
    """Measurement recorder for this test (CSV, JUnit properties, notes)."""
    return benchlib.Recorder(logdir, request.node.nodeid.split("::")[-1], request.node.user_properties)


@pytest.fixture
def operator(pytestconfig, rec):
    """Prompts the operator for manual steps; answers are logged."""
    return benchlib.Operator(pytestconfig, rec)


@pytest.fixture
def meter(operator, rec):
    """Manual meter entry: meter.read(name, unit, setup) -> float, recorded."""
    return benchlib.Meter(operator, rec)


def _port(var):
    url = benchlib.env(var)
    if not url:
        pytest.skip(f"{var} is not set (CP2102 port, for example /dev/ttyUSB0)")
    return url


def _make_board(name, port_var, serial_var, image_var, request, rec, bench_state, operator):
    url = _port(port_var)
    ocd = benchlib.OpenOCD(rec.dir, serial=benchlib.env(serial_var))
    elf = benchlib.elf_path(image_var, benchlib.IMAGES["debug"][1])
    marker = request.node.get_closest_marker("image")
    if marker:
        elf = benchlib.image(marker.args[0])
    if not elf.exists():
        pytest.skip(f"firmware image {elf} not built")
    board = benchlib.Board(name, url, rec, ocd, elf)
    key = (name, str(elf))
    if benchlib.env("BM_NO_FLASH") != "1" and bench_state["flashed"].get(name) != str(elf):
        board.flash(elf)
        bench_state["flashed"][name] = str(elf)
        if benchlib.env("BM_POWER_CYCLE_AFTER_FLASH", "1") == "1":
            operator.power_cycle("flashing left the debugger enabled")
    board.open()
    if not board.alive():
        m = board.mark()
        board.ocd.reset()
        board.wait_boot(m, timeout=5.0)
    bench_state.setdefault("boards", {})[key] = True
    return board


@pytest.fixture
def board(request, rec, bench_state, operator):
    """The node under test: flashed (once per image), reset, port open.

    Flashing uses OpenOCD with board/stm32f4discovery.cfg; the CP2102 port
    comes from BM_PORT. The yielded Board wraps a bmtool Client (request(),
    info(), stats(), test_run(), fault(), get_crash()) that records a
    transcript in the test's log folder. Tests not marked `fi` are checked
    for unexpected crash records afterwards (feeds HIL-MPU-01).
    """
    b = _make_board("node", "BM_PORT", "BM_STLINK_SERIAL", "BM_ELF", request, rec, bench_state, operator)
    m = b.mark()
    b.request(benchlib.protocol.RESET, timeout=0.5)
    b.wait_boot(m, timeout=5.0)
    start_crashes = b.info()["crash_count"]
    yield b
    try:
        if b.client and request.node.get_closest_marker("fi") is None and b.alive():
            end = b.info()["crash_count"]
            bench_state["tests_checked"] += 1
            if end != start_crashes:
                r = b.crash(0)
                bench_state["unexpected_crashes"].append(
                    (request.node.nodeid, r["reason_name"] if r else "?", r["cfsr_names"] if r else []))
    finally:
        b.close()


@pytest.fixture
def can_peer(request, rec, bench_state, operator):
    """Second node on the CAN bus (and spare GPIOs) on BM_PORT_PEER."""
    b = _make_board("peer", "BM_PORT_PEER", "BM_STLINK_SERIAL_PEER", "BM_ELF_PEER", request, rec, bench_state,
                    operator)
    yield b
    b.close()


@pytest.fixture
def ocd(rec):
    """OpenOCD attached as a debugger (TCL RPC). Sets DHCSR.C_DEBUGEN.

    Teardown shuts OpenOCD down; the operator then power-cycles the board so
    later tests see no debugger.
    """
    o = benchlib.OpenOCD(rec.dir, serial=benchlib.env("BM_STLINK_SERIAL")).start()
    yield o
    o.stop()


@pytest.fixture
def la(rec):
    """Logic analyzer (sigrok-cli, fx2lafw). Captures go to the test's log folder."""
    import la as la_mod

    a = la_mod.Analyzer()
    if not a.present():
        pytest.skip(f"no {a.driver} analyzer found by sigrok-cli --scan")
    a.outdir = rec.dir
    return a


@pytest.fixture
def ambient(operator):
    """Ambient temperature in degC, from BM_AMBIENT_C or the operator."""
    v = benchlib.env("BM_AMBIENT_C") or operator.ask("Ambient temperature in degC")
    return float(v)


def pytest_report_header(config):
    if benchlib.hil_enabled():
        return [f"hil: logs in {config._bm_logdir}", f"hil: port {os.environ.get('BM_PORT', '(unset)')}"]
    return [f"hil: BM_HIL is not 1, every test is skipped ({SKIP_REASON})"]
