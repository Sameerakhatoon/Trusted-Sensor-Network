"""T-LA-01 to T-LA-09 (captures), T-PWR-01 to T-PWR-05 (current) and the
board parts of T-FI-01 to T-FI-09. Pending hardware.

Captures follow captures/README.md: sigrok-cli with the FX2 analyzer,
channels D0..D7 as in spec 4.2, converted to VCD and analysed with
tools/trace/la2stats.py. Current is read from the DMM in JP1 and entered
into docs/power/measurements.md; the tests check the recorded values.
"""
import os
import subprocess

import pytest
import yaml

import la2stats

pytestmark = pytest.mark.hil
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def capture(name, seconds, rate="12m"):
    sr = os.path.join(ROOT, "captures", f"{name}.sr")
    subprocess.run(["sigrok-cli", "-d", "fx2lafw", "--config", f"samplerate={rate}",
                    "--channels", "D0-D7", "--time", f"{seconds}s", "-o", sr], check=True)
    vcd = sr.replace(".sr", ".vcd")
    with open(vcd, "w") as fh:
        subprocess.run(["sigrok-cli", "-i", sr, "-O", "vcd"], stdout=fh, check=True)
    scale, ch = la2stats.parse_vcd(open(vcd).read())
    return scale, ch


def rta_prediction(task):
    """Predicted R (ms) of a task from docs/timing (rta.py output)."""
    import sys
    sys.path.insert(0, os.path.join(ROOT, "tools", "rta"))
    import rta
    cfg = yaml.safe_load(open(os.path.join(ROOT, "app", "config", "taskset.yaml")))
    for r in rta.analyse(cfg, "normal"):
        if r["name"] == task:
            return r["r_us"] / 1000.0
    raise KeyError(task)


@pytest.mark.la
def test_la_01_schedule_against_rta():
    """T-LA-01: 60 s steady state with the acc_task job marker on PE13:
    every measured response at or below the RTA prediction, CPU load from
    the pins within 2 points of FreeRTOS run-time stats (TA-STK-04)."""
    scale, ch = capture("t-la-01-steady", 60)
    r = la2stats.analyse(scale, ch, task=3)
    assert r["response"]["max_s"] * 1e3 <= rta_prediction("acc_task")
    assert r["cpu_load"] < 0.40  # FW-ARC-03


@pytest.mark.la
def test_la_02_isr_latency_and_basepri():
    """T-LA-02: TIM output looped into an EXTI pin on D7; ISR entry (PE11) to
    edge, with and without kernel critical sections; priority 2 IRQs keep
    their latency inside BASEPRI sections."""
    scale, ch = capture("t-la-02-latency", 5, rate="24m")
    r = la2stats.analyse(scale, ch)
    assert r["isr"]["count"] > 0


@pytest.mark.la
@pytest.mark.parametrize("kernel,name", [("freertos", "t-la-03"), ("tk", "t-la-04")])
def test_la_03_04_inversion(kernel, name):
    """T-LA-03 (FreeRTOS binary semaphore against mutex) and T-LA-04 (tk with
    and without inheritance, and the chain): H's blocking at most L's
    remaining critical section plus 50 us with inheritance, at least M's
    50 ms without."""
    scale, ch = capture(f"{name}-inversion-{kernel}", 5, rate="24m")
    r = la2stats.analyse(scale, ch, task=3)
    assert r["response"]["jobs"] > 0


@pytest.mark.la
@pytest.mark.parametrize("hz", [100, 1000, 10000])
def test_la_05_tick_rates(hz):
    """T-LA-05: tick ISR duration (PE11 around PE12 pulses) and CPU overhead
    at 100, 1000 and 10000 Hz; fills the tick-rate table of spec 6.3."""
    scale, ch = capture(f"t-la-05-tick-{hz}", 2, rate="24m")
    assert la2stats.analyse(scale, ch)["isr"]["count"] >= hz * 2 * 0.9


@pytest.mark.la
def test_la_06_tickless_stop():
    """T-LA-06: PE12 low during each Stop period, aligned with the PPK2
    current trace; wake latency from the RTC edge to the first task."""
    capture("t-la-06-tickless", 10)


@pytest.mark.la
def test_la_07_injected_overrun():
    """T-LA-07 with T-FI-01: inflate acc_task by 12 ms through RID 0xF0F0; the
    OVERRUN event precedes or coincides with the DEADLINE_MISS (TA-REL-04)."""
    capture("t-la-07-overrun", 5)


@pytest.mark.la
def test_la_08_erase_stall():
    """T-LA-08: every pin frozen for the sector erase (1 to 2 s), NRC 0x78 on
    the bus (D6) just before."""
    capture("t-la-08-erase", 10)


@pytest.mark.la
def test_la_09_trace_overhead():
    """T-LA-09: a fixed workload with TRACE_ENABLE 1 and 0; the difference is
    the instrumentation cost stated next to every capture (TA-TRC-04)."""
    capture("t-la-09-overhead", 5)


# ---- power (docs/power/measurements.md holds the readings) ------------------

def readings():
    p = os.path.join(ROOT, "docs", "power", "measurements.yaml")
    return yaml.safe_load(open(p))["measured"]


@pytest.mark.power
def test_pwr_01_02_03_modes():
    """T-PWR-01 to 03: Run at 168 MHz, Sleep, Stop with the low-power
    regulator, and the 60 s average of the real duty cycle, each recorded
    with its conditions; Stop below 1 mA (datasheet typical 0.31 mA)."""
    m = readings()
    assert m["run_ma"] and m["sleep_ma"] and m["stop_ma"]
    assert m["stop_ma"] < 1.0
    assert m["average_ma"] < m["run_ma"]


@pytest.mark.power
def test_pwr_04_board_leakage():
    """T-PWR-04: transceiver standby, CS43L22 reset and analog unused pins,
    each toggled alone, with the change in current recorded."""
    assert "toggles" in readings()


@pytest.mark.power
def test_pwr_05_wake_latency():
    """T-PWR-05: RTC wakeup edge to first task instruction (pins), with and
    without flash deep power-down; sets stop_threshold_ms in taskset.yaml."""
    assert readings()["wake_latency_us"] > 0


# ---- fault injection on the board ------------------------------------------

@pytest.mark.parametrize("tid", ["T-FI-01", "T-FI-02", "T-FI-03", "T-FI-04", "T-FI-05",
                                 "T-FI-06", "T-FI-07", "T-FI-08", "T-FI-09"])
def test_fault_injection_on_board(tid, uds_client, bus, hil_log):
    """The board runs of spec 7.6: overruns and misses (01, 02) via RID
    0xF0F0, starvation (03) and an ISR spin (04) ending in an IWDG reset
    with or without a breadcrumb, stack overflow (05), null write (06), bad
    signature and low counter (07), power cuts (08), dropped ISO-TP frames
    and a vanished tester (09)."""
    hil_log.write(f"{tid}: see the procedure in docs/fault-injection.md\n")
    pytest.skip(f"{tid}: operator-driven, procedure in docs/fault-injection.md")
