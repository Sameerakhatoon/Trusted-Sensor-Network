# SPDX-License-Identifier: Apache-2.0
"""Milestone M2 hardware tests: interrupts, time base, crash capture.

Spec 7.4 and 8a M2 Mh: HIL-IRQ-01, HIL-IRQ-02, HIL-TIME-01, HIL-TIME-02,
HIL-FLT-01, HIL-FLT-02, HIL-FLT-04. Latency results also go into
docs/perf/latency.md by hand after a bench run.
"""
import statistics
import struct
import time

import pytest

import benchlib
from benchlib import FAULTS, addr2line, case_block_lines, elf_read, ppm

pytestmark = [pytest.mark.hil]

FI_SRC = benchlib.ROOT / "apps" / "test_agent" / "fault_inject.c"
CYCLES_PER_US = 168


def test_hil_irq_01_exti_one_callback_per_edge(board, rec):
    """HIL-IRQ-01: EXTI edge to handler, PR cleared once per edge, at 10 kHz.

    Requirements: BM-IRQ-04, BM-IRQ-06.

    Bench setup:
        Self-test jumper PD12 (TIM4 CH1) to PB4. PB4 is EXTI line 4; the
        firmware moves line 4 from the PE4 software test line to port B for
        this test (SYSCFG_EXTICR2), which bm_exti_config() refuses while PE4
        still owns it, so the command releases PE4 first.

    Procedure:
        1. TEST_RUN exti_loop_count with frequency 10,000 Hz and 2,000 ms:
           TIM4 CH1 runs at 10 kHz, 50 percent; EXTI 4 on rising edges of PB4
           counts callbacks; the TIM4 update interrupt counts periods; the
           handler also counts entries where PR was still set after the clear.
        2. Repeat at 1 kHz as a sanity point.

    Expected values:
        callbacks == TIM4 periods (plus or minus 1 for the window edges),
        about 20,000 at 10 kHz over 2 s; PR-still-set count 0.

    Pass criterion (spec 7.4): one callback per edge at 10 kHz input from
    TIM4 looped back.
    """
    for hz in (10_000, 1_000):
        _st, body = board.tr("exti_loop_count", struct.pack("<II", hz, 2000), timeout=5.0)
        callbacks, periods, pr_stuck = struct.unpack("<III", body[:12])
        rec(f"callbacks_{hz}hz", callbacks)
        rec(f"tim4_periods_{hz}hz", periods)
        rec(f"pr_still_set_{hz}hz", pr_stuck)
        assert periods >= hz * 2 * 0.99, "TIM4 did not run for the full window"
        assert abs(callbacks - periods) <= 1, f"{callbacks} callbacks for {periods} edges at {hz} Hz"
        assert pr_stuck == 0


@pytest.mark.la
def test_hil_irq_02_latency_and_jitter_with_basepri(board, la, rec):
    """HIL-IRQ-02: interrupt latency and jitter, with and without BASEPRI.

    Requirements: BM-IRQ-07.

    Bench setup:
        Jumper PD12 to PB4. Analyzer D5 on PD12 (TIM4 CH1, the event), D4 on
        TP0 (PE7, set as the first action of the EXTI 4 handler and cleared
        before return). 24 MS/s gives 41.7 ns (7 core cycles) resolution.

    Procedure:
        1. Mode 0: TEST_RUN irq_latency, 10,000 events at 10 kHz, main loop
           idle. Capture 1.5 s.
        2. Mode 1: the same with main repeatedly entering a BASEPRI level 5
           critical section of a fixed length (the EXTI test priority is
           numerically above 5, so it is masked while main holds it).
        3. Mode 2: the same with a PRIMASK critical section, for comparison.
        4. For each mode compute PD12 rising to TP0 rising: min, mean, max.
           The firmware also returns its own DWT-based min/max for a
           cross-check.

    Expected values:
        Mode 0: about 12 cycles hardware entry plus the stub, so roughly
        0.1 to 0.3 us, max close to min. Mode 1 and 2: max grows by the
        critical-section length; min unchanged.

    Pass criterion (spec 7.4): latency distribution recorded (min, mean, max
    over 10,000 events); critical-section effect quantified.
    """
    results = {}
    for mode, label in ((0, "idle"), (1, "basepri"), (2, "primask")):
        proc, cap = la.start(rec.path(f"latency-{label}.sr"), "24m", time_ms=1500)
        time.sleep(1.0)
        _st, body = board.tr("irq_latency", struct.pack("<IB", 10_000, mode), timeout=5.0)
        la.finish(proc)
        d = [x * 1e9 for x in cap.delays_s(5, 4)]
        assert len(d) >= 10_000, f"{label}: only {len(d)} events captured"
        d = d[:10_000]
        results[label] = (min(d), statistics.fmean(d), max(d))
        fw_min, fw_max = struct.unpack("<II", body[:8])
        rec(f"{label}_min", round(min(d), 1), "ns")
        rec(f"{label}_mean", round(statistics.fmean(d), 1), "ns")
        rec(f"{label}_max", round(max(d), 1), "ns")
        rec(f"{label}_stdev", round(statistics.pstdev(d), 1), "ns")
        rec(f"{label}_dwt_min_max", f"{fw_min}/{fw_max}", "cycles")
    rec("basepri_extra_max", round(results["basepri"][2] - results["idle"][2], 1), "ns")
    rec("primask_extra_max", round(results["primask"][2] - results["idle"][2], 1), "ns")
    assert results["basepri"][2] >= results["idle"][2], "critical section had no visible effect"


@pytest.mark.la
@pytest.mark.parametrize("backend", [
    "systick",
    pytest.param("tim2", marks=pytest.mark.image("tim2")),
])
def test_hil_time_01_drift_against_analyzer(board, la, rec, backend):
    """HIL-TIME-01: SysTick and TIM2 time bases against the analyzer, 60 s.

    Requirements: BM-TIME-01, BM-TIME-02.

    Bench setup:
        Analyzer D5 on TP1 (PE8). The SysTick backend runs in the default
        image (build/fw-debug); the TIM2 backend in the fw-tim2 preset image
        (BM_ELF_TIM2). The analyzer's crystal is the reference: note its
        tolerance in the log (typically 20 to 50 ppm), and if the drift is
        near the limit, repeat with the analyzer calibrated against MCO1
        (HIL-CLK-01).

    Procedure:
        1. TEST_RUN time_pulse with period 1000 ms and 61 pulses: TP1 rises
           each time the selected time base passes the next whole second.
        2. Capture 63 s at 1 MS/s (1 us resolution, 0.02 ppm over 60 s).
        3. Drift = (time between the first and the 61st rising edge - 60 s)
           / 60 s.
        4. As a second opinion, read TEST_RUN time at the start and end and
           compare with the host's monotonic clock (USB latency limits this
           to a few ms, so it is recorded, not judged).

    Expected values:
        Both backends derive from the 8 MHz crystal through the PLL, so the
        drift is the crystal error, a few tens of ppm at most.

    Pass criterion (spec 7.4): drift under 50 ppm.
    """
    _st, t0 = board.tr("time")
    h0 = time.monotonic()
    proc, cap = la.start(rec.path(f"time-{backend}.sr"), "1m", time_ms=63_000)
    time.sleep(1.0)
    board.tr("time_pulse", struct.pack("<II", 1000, 61), timeout=2.0)
    la.finish(proc, timeout=180)
    _st, t1 = board.tr("time")
    h1 = time.monotonic()
    rises = cap.edges(5, "rise")
    assert len(rises) >= 61, f"only {len(rises)} pulses"
    span = (rises[60] - rises[0]) / cap.samplerate
    drift = ppm(span, 60.0)
    rec(f"{backend}_span", round(span, 7), "s")
    rec(f"{backend}_drift", round(drift, 2), "ppm")
    dev_ms = struct.unpack("<I", t1[:4])[0] - struct.unpack("<I", t0[:4])[0]
    rec(f"{backend}_host_compare", round(ppm(dev_ms / 1000.0, h1 - h0), 1), "ppm")
    assert abs(drift) < 50.0


@pytest.mark.la
def test_hil_time_02_delay_us_accuracy(board, la, rec):
    """HIL-TIME-02: bm_delay_us for 1, 10, 100 and 1000 us; CYCCNT running.

    Requirements: BM-TIME-04, BM-TIME-05.

    Bench setup:
        Analyzer D5 on TP1 (PE8).

    Procedure:
        1. TEST_RUN delay_us with 0 us to measure the call overhead in
           cycles (DWT CYCCNT before and after).
        2. TEST_RUN delay_us with 1, 10, 100, 1000 us; convert cycles to us
           at 168 MHz. A non-zero, increasing count shows CYCCNT runs.
        3. TEST_RUN delay_pulse with each value and 100 repetitions: TP1 is
           high for the duration of each bm_delay_us call. Capture at
           24 MS/s and take the mean high time.

    Expected values:
        Cycle counts about 168 x delay; pulse widths equal the delay plus
        the measured overhead (the BSRR writes add a few cycles).

    Pass criterion (spec 7.4): within 1 us plus the measured overhead.
    """
    _st, body = board.tr("delay_us", struct.pack("<I", 0))
    overhead_us = struct.unpack("<I", body[:4])[0] / CYCLES_PER_US
    rec("overhead", round(overhead_us, 3), "us")
    last = 0
    for us in (1, 10, 100, 1000):
        _st, body = board.tr("delay_us", struct.pack("<I", us))
        cycles = struct.unpack("<I", body[:4])[0]
        assert cycles > last, "CYCCNT not running or not increasing"
        last = cycles
        measured = cycles / CYCLES_PER_US
        rec(f"dwt_{us}us", round(measured, 3), "us")
        assert abs(measured - us) <= 1.0 + overhead_us

        proc, cap = la.start(rec.path(f"delay-{us}us.sr"), "24m", time_ms=max(300, us // 5))
        time.sleep(1.0)
        board.tr("delay_pulse", struct.pack("<II", us, 100), timeout=3.0)
        la.finish(proc)
        highs = cap.high_times_s(5)
        assert len(highs) >= 100, f"{us} us: {len(highs)} pulses captured"
        mean_us = statistics.fmean(highs[:100]) * 1e6
        rec(f"pin_{us}us", round(mean_us, 3), "us")
        assert abs(mean_us - us) <= 1.0 + overhead_us + 2 * cap.sample_ns / 1000.0


@pytest.mark.fi
@pytest.mark.parametrize("kind", sorted(FAULTS))
def test_hil_flt_01_record_and_summary_line(board, rec, kind):
    """HIL-FLT-01: each FI-FLT fault kind gives a record and a summary line.

    Requirements: BM-UART-07, BM-FLT-04, BM-FLT-06.

    Bench setup:
        CP2102 on PA2/PA3. No debugger attached (power-cycle after flashing
        so DHCSR.C_DEBUGEN is clear, otherwise the handler stops at BKPT).

    Procedure:
        1. CLEAR_CRASH.
        2. FAULT_INJECT <kind>. The reply goes out first, the fault follows.
        3. Wait for the polled summary line "CRASH <reason> pc=... lr=...
           cfsr=..." written by bm_uart_panic_write() before the reset.
        4. Wait for the boot banner; GET_CRASH slot 0 (newest in the flash
           ring, copied there on boot).
        5. Check the record and compare its PC with the summary line.

    Expected values (spec 7.6):
        null_read MEMMANAGE DACCVIOL with MMFAR 0; unmapped_read BUSFAULT
        PRECISERR with BFAR; thumb_clear USAGEFAULT INVSTATE; unmapped_write
        BUSFAULT (PRECISERR in the debug build, DISDEFWBUF on); div_zero
        DIVBYZERO; unaligned UNALIGNED; udf UNDEFINSTR; nocp NOCP;
        fpu_context UNDEFINSTR with FPU_FRAME; assert_main and assert_isr
        ASSERT; unhandled_irq UNHANDLED_IRQ with VECTACTIVE 95 (CRYP, IRQ 79);
        corrupt_msp FRAME_INVALID.

    Pass criterion (spec 7.4): record valid (magic, version, size, CRC) and
    the summary line seen.
    """
    exp = FAULTS[kind]
    board.clear_crash()
    m = board.mark()
    st, _ = board.fault(kind)
    assert st == 0
    line = board.wait_for("CRASH ", m, timeout=3.0)
    assert line, "no polled summary line before the reset"
    rec("summary", line)
    board.wait_boot(m, timeout=5.0)
    r = board.crash(0)
    assert r is not None, "no record in the flash ring"
    rec("reason", r["reason_name"], cfsr=",".join(r["cfsr_names"]), flags=",".join(r["flag_names"]))
    assert r["valid"]
    assert "DEBUGGER" not in r["flag_names"], "debugger still enabled: power-cycle the board"
    if exp["reason"]:
        assert r["reason_name"] == exp["reason"]
        assert line.split()[1] == exp["reason"]
    for bit in exp["bits"]:
        assert bit in r["cfsr_names"], f"{bit} missing from CFSR {r['cfsr_names']}"
    for fl in exp.get("flags", []):
        assert fl in r["flag_names"]
    if kind == "null_read":
        assert r["mmfar"] == 0
    if kind == "unmapped_read":
        assert r["bfar"] == 0xA0000000
    if "vector" in exp:
        assert r["icsr"] & 0x1FF == exp["vector"]
    assert f"pc={r['pc']:08x}" in line


@pytest.mark.fi
def test_hil_flt_02_bkpt_with_debugger_reset_without(board, ocd, operator, rec):
    """HIL-FLT-02: with a debugger the handler stops at BKPT; without, it resets.

    Requirements: BM-FLT-07.

    Bench setup:
        ST-LINK USB connected; OpenOCD attached through its TCL port (the
        `ocd` fixture), which sets DHCSR.C_DEBUGEN.

    Procedure:
        1. With OpenOCD attached: FAULT_INJECT udf. Poll DHCSR until S_HALT
           (2 s at most). Read the PC and the halfword at the PC.
        2. Resume; the handler continues to NVIC_SystemReset(). Wait for the
           banner; the record carries the DEBUGGER flag.
        3. Shut OpenOCD down and power-cycle the board (C_DEBUGEN is cleared
           only by a power-on reset).
        4. FAULT_INJECT udf again: no halt, the board resets on its own within
           2 s and the record has no DEBUGGER flag.

    Expected values:
        Halted at a BKPT instruction (halfword 0xBExx) inside the fault
        path; no BKPT is executed without a debugger (it would escalate to
        HardFault and lock the handler).

    Pass criterion (spec 7.4): behaviour as specified.
    """
    board.clear_crash()
    m = board.mark()
    board.fault("udf")
    deadline = time.monotonic() + 2.0
    halted = False
    while time.monotonic() < deadline and not halted:
        halted = bool(ocd.read32(benchlib.DHCSR) & benchlib.DHCSR_S_HALT)
    assert halted, "core did not halt with a debugger attached"
    pc = ocd.pc()
    insn = ocd.read16(pc)
    rec("halt_pc", f"0x{pc:08x}", insn=f"0x{insn:04x}")
    assert insn & 0xFF00 == 0xBE00, "halted, but not at a BKPT"
    ocd.cmd("resume")
    board.wait_boot(m, timeout=5.0)
    r = board.crash(0)
    assert r and "DEBUGGER" in r["flag_names"]

    ocd.stop()
    operator.power_cycle()
    board.wait_boot(0, timeout=10.0)
    m = board.mark()
    t0 = time.monotonic()
    board.fault("udf")
    board.wait_boot(m, timeout=5.0)
    rec("reset_after_fault", round(time.monotonic() - t0, 3), "s")
    r = board.crash(0)
    assert r and "DEBUGGER" not in r["flag_names"]


@pytest.mark.fi
@pytest.mark.parametrize("kind", [k for k in sorted(FAULTS) if FAULTS[k]["where"] or "function" in FAULTS[k]])
def test_hil_flt_04_host_decode_to_source_line(board, rec, kind):
    """HIL-FLT-04: host decode of every record kind to the injection site.

    Requirements: BM-FLT-09.

    Bench setup:
        As HIL-FLT-01. The ELF of the flashed image must be the one in
        build/ (or BM_ELF); arm-none-eabi-addr2line on the PATH.

    Procedure:
        1. FAULT_INJECT <kind>, wait for the reboot, GET_CRASH slot 0.
        2. Find the ELF by the record's build ID (bmtool crash.find_elf over
           the image's folder); it must be the flashed image.
        3. addr2line on the address that marks the injection site: the PC for
           precise faults, the LR for a bad branch target (INVSTATE), the
           assert PC for ASSERT records.
        4. Compare file and line with the matching case block in
           apps/test_agent/fault_inject.c (or the function, for the ISR
           assert). For the extended FPU frame, also check the halfword at the
           PC in the ELF is the UDF #1 encoding (0xDE01), which proves the
           stacked PC was read at the right offset.

    Expected values:
        File fault_inject.c; line inside the case block of the kind.

    Pass criterion (spec 7.4): file and line match the injection site.
    """
    exp = FAULTS[kind]
    m = board.mark()
    board.fault(kind)
    board.wait_boot(m, timeout=5.0)
    r = board.crash(0)
    assert r and r["valid"]
    found = benchlib.bm_crash.find_elf(r["build_id"], [str(board.elf.parent)])
    assert found and found.endswith(board.elf.name), "build ID does not match the flashed ELF"
    addr = r[exp["where"]]
    func, fname, line = addr2line(board.elf, addr)
    rec("decoded", f"{func} {fname}:{line}", addr=f"0x{addr:08x}")
    assert fname == "fault_inject.c"
    if "function" in exp:
        assert func == exp["function"]
    else:
        lo, hi = case_block_lines(FI_SRC, exp["case"])
        assert lo <= line <= hi, f"line {line} outside case {exp['case']} ({lo}..{hi})"
    if kind == "assert_main":
        assert r["assert_line"] == line
    if kind == "fpu_context":
        assert struct.unpack("<H", elf_read(board.elf, r["pc"] & ~1, 2))[0] == 0xDE01
