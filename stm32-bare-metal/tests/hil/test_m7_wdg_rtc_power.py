# SPDX-License-Identifier: Apache-2.0
"""Milestone M7 hardware tests: watchdogs, reset causes, RTC, low power.

Spec 7.4 and 8a M7 Mh: HIL-WDG-01 to HIL-WDG-03, HIL-RST-01, HIL-RST-02,
HIL-RTC-01 to HIL-RTC-03, HIL-PWR-01 to HIL-PWR-05.

The IWDG keeps running across a system reset once started (only a power-on
reset stops it), so tests that start it end with an operator power cycle.
Current measurements need JP1 removed and the meter in series (IDD), and a
board that has been power-cycled since the last debugger attach: OpenOCD's
stm32f4x target script sets DBGMCU_CR DBG_SLEEP, DBG_STOP and DBG_STANDBY,
which keep clocks running in low-power modes.
"""
import datetime
import struct
import threading
import time

import pytest

import benchlib
from benchlib import DS, WAKE_ACC, WAKE_CAN, WAKE_RTC, WAKE_UART, WAKE_WKUP_PIN

pytestmark = [pytest.mark.hil]

RTC_BKP4R = 0x40002800 + 0x50 + 4 * 4


@pytest.mark.la
@pytest.mark.parametrize("calibrated", [0, 1], ids=["nominal_lsi", "measured_lsi"])
def test_hil_wdg_01_iwdg_timeout_on_trace_pin(board, la, operator, rec, calibrated):
    """HIL-WDG-01: IWDG timeout from the last refresh to reset, on a trace pin.

    Requirements: BM-WDG-01, BM-WDG-02.

    Bench setup:
        Analyzer D6 on TP2 (PE9), D7 on NRST (header P1; the internal reset
        drives NRST low, so the IWDG reset is visible there).

    Procedure:
        1. TEST_RUN lsi: measured LSI frequency.
        2. TEST_RUN iwdg_timeout_trace with 200 ms and the calibration flag:
           0 = reload from the nominal 32 kHz, 1 = reload from the measured
           LSI. The firmware pulses TP2 at every refresh, refreshes 5 times,
           then stops.
        3. Capture 3 s at 1 MS/s triggered on TP2. Timeout = last TP2 rising
           edge to NRST falling edge.
        4. Wait for the banner: reset cause IWDG. Power-cycle.

    Expected values:
        Nominal: 200 ms x 32 kHz / LSI (17 to 47 kHz gives 136 to 376 ms).
        Calibrated: 200 ms.

    Pass criterion (spec 7.4): timeout recorded; calibrated value within
    5 percent of the request.
    """
    _st, b = board.tr("lsi", timeout=2.0)
    lsi = struct.unpack("<I", b[:4])[0]
    rec("lsi_hz", lsi)
    proc, cap = la.start(rec.path("iwdg.sr"), "1m", time_ms=3000, trigger="D6=r")
    time.sleep(1.0)
    m = board.mark()
    board.tr("iwdg_timeout_trace", struct.pack("<IB", 200, calibrated))
    la.finish(proc)
    board.wait_boot(m, timeout=5.0)
    refreshes = cap.edges(6, "rise")
    resets = cap.edges(7, "fall")
    assert refreshes and resets, "no refresh pulses or no NRST edge captured"
    last = max(r for r in refreshes if r < resets[0])
    timeout_ms = (resets[0] - last) / cap.samplerate * 1000
    predicted = 200.0 * 32000 / lsi if not calibrated else 200.0
    rec("timeout", round(timeout_ms, 2), "ms", predicted_ms=round(predicted, 1))
    assert board.info()["reset_cause"] == "IWDG"
    if calibrated:
        assert abs(timeout_ms - 200.0) <= 10.0
    operator.power_cycle("stop the IWDG")


@pytest.mark.parametrize("build", ["debug", pytest.param("release", marks=pytest.mark.image("release"))])
def test_hil_wdg_02_watchdogs_frozen_only_in_debug(board, ocd, operator, rec, build):
    """HIL-WDG-02: debug build freezes the watchdogs while halted; release not.

    Requirements: BM-WDG-04.

    Bench setup:
        ST-LINK attached through OpenOCD (the `ocd` fixture). The release case
        uses the fw-release image (BM_ELF_RELEASE), which has no test
        commands, so the IWDG is started from the debugger.

    Procedure:
        1. Debug image: TEST_RUN iwdg 500 ms (the main loop keeps refreshing).
           Release image: halt, write 0xCCCC to IWDG_KR (start with the reset
           prescaler and reload, about 512 ms at 32 kHz), resume.
        2. Read DHCSR once to clear the sticky S_RESET_ST bit; read
           DBGMCU_APB1_FZ (DBG_IWDG_STOP bit 12, DBG_WWDG_STOP bit 11).
        3. Halt the core for 10 s, read DHCSR again, resume.
        4. Debug: S_RESET_ST clear, PING answers, same boot count. Release:
           S_RESET_ST set (the IWDG reset the core while it was halted).
        5. Power-cycle (clears the debugger enable and the IWDG).

    Expected values:
        Debug: freeze bits set, no reset in 10 s. Release: freeze bits clear,
        reset within about 0.5 s of the halt.

    Pass criterion (spec 7.4): behaviour as specified.
    """
    boot0 = board.info()["boot_count"]
    if build == "debug":
        board.tr("iwdg", struct.pack("<I", 500))
    else:
        ocd.cmd("halt")
        ocd.write32(benchlib.IWDG_KR, 0xCCCC)
        ocd.cmd("resume")
    ocd.read32(benchlib.DHCSR)
    fz = ocd.read32(benchlib.DBGMCU_APB1_FZ)
    rec("dbgmcu_apb1_fz", f"0x{fz:08x}")
    ocd.cmd("halt")
    time.sleep(10.0)
    dhcsr = ocd.read32(benchlib.DHCSR)
    ocd.cmd("resume")
    reset_seen = bool(dhcsr & benchlib.DHCSR_S_RESET_ST)
    rec("reset_while_halted", reset_seen)
    if build == "debug":
        assert fz & benchlib.DBG_IWDG_STOP and fz & benchlib.DBG_WWDG_STOP
        assert not reset_seen
        assert board.alive() and board.info()["boot_count"] == boot0
    else:
        assert not fz & (benchlib.DBG_IWDG_STOP | benchlib.DBG_WWDG_STOP)
        assert reset_seen
    ocd.stop()
    operator.power_cycle()


def test_hil_wdg_03_stop_right_after_reload_change(board, operator, rec):
    """HIL-WDG-03: Stop entry right after an IWDG reload change does not hang.

    Requirements: BM-WDG-03.

    Bench setup:
        Board only. About 20 minutes.

    Procedure:
        1. TEST_RUN iwdg_reload_stop with 1,000 cycles: the IWDG runs with a
           4 s timeout; each cycle writes a new RLR (alternating two values)
           and enters Stop at once with the RTC wake-up at 1 s. The driver
           must wait for RVU and PVU to clear before Stop (erratum "RVU and
           PVU flags are not reset in Stop mode"); without that, the next
           wait on RVU never ends and the IWDG resets the board.
        2. Reply: cycles completed. GET_INFO: boot count unchanged.
        3. Power-cycle.

    Expected values:
        1,000 cycles, no reset.

    Pass criterion (spec 7.4): no unexpected reset in 1,000 cycles.
    """
    boot0 = board.info()["boot_count"]
    _st, b = board.tr("iwdg_reload_stop", struct.pack("<I", 1000), timeout=1500.0)
    done = struct.unpack("<I", b[:4])[0]
    info = board.info()
    rec("cycles", done)
    assert done == 1000
    assert info["boot_count"] == boot0 and info["reset_cause"] != "IWDG"
    operator.power_cycle("stop the IWDG")


def test_hil_rst_01_six_reset_causes(board, operator, rec):
    """HIL-RST-01: each reset cause produced on purpose and reported.

    Requirements: BM-WDG-08, BM-RST-01, BM-RST-05.

    Bench setup:
        Board only; ST-LINK for NRST. VBAT is tied to VDD on the Discovery,
        so a power cycle clears the backup registers that hold the per-cause
        counters: the power cycle comes first.

    Procedure:
        1. Power cycle: cause POR (PORRSTF and BORRSTF are both set; POR wins
           in the documented priority).
        2. NRST through the ST-LINK: cause PIN.
        3. RESET command: cause SOFTWARE.
        4. LOWPOWER Standby with the RTC wake-up at 2 s: cause STANDBY_WAKE.
        5. TEST_RUN wwdg, then FAULT_INJECT hang: cause WWDG; wwdg_resets +1.
        6. TEST_RUN iwdg 100 ms with check-ins blocked: cause IWDG;
           iwdg_resets +1. Power-cycle to stop the IWDG.
        After each: the banner's reset field, GET_INFO reset cause and raw
        RCC_CSR, STATS diag counters and boot count.

    Expected values:
        The six causes in that order; boot count +1 each time after step 1;
        each watchdog counter +1 for its own reset only.

    Pass criterion (spec 7.4): 6 causes correct.
    """
    results = []

    def check(expected, before):
        info = board.info()
        d = board.stats_named()["diag"]
        results.append((expected, info["reset_cause"], f"0x{info['rcc_csr']:08x}"))
        assert info["reset_cause"] == expected, f"expected {expected}, got {info['reset_cause']}"
        assert board.banners and f"reset {expected}" in board.banners[-1]
        if before is not None:
            assert d["boot_count"] == before["boot_count"] + 1
        return d

    m = board.mark()
    operator.power_cycle("produce a power-on reset")
    board.wait_boot(m, timeout=10.0)
    d = check("POR", None)
    board.pin_reset()
    d = check("PIN", d)
    board.soft_reset()
    d = check("SOFTWARE", d)
    m = board.mark()
    board.lowpower(3, WAKE_RTC, 2)
    board.wait_boot(m, timeout=8.0)
    d = check("STANDBY_WAKE", d)
    m = board.mark()
    board.tr("wwdg")
    board.fault("hang")
    board.wait_boot(m, timeout=5.0)
    w = check("WWDG", d)
    assert w["wwdg_resets"] == d["wwdg_resets"] + 1 and w["iwdg_resets"] == d["iwdg_resets"]
    m = board.mark()
    board.tr("iwdg", struct.pack("<IB", 100, 1))
    board.wait_boot(m, timeout=5.0)
    i = check("IWDG", w)
    assert i["iwdg_resets"] == w["iwdg_resets"] + 1 and i["wwdg_resets"] == w["wwdg_resets"]
    rec("causes", results)
    operator.power_cycle("stop the IWDG")


@pytest.mark.parametrize("reason", ["crash", "assert", "host", "main_returned"])
def test_hil_rst_02_software_reset_reasons(board, rec, reason, request):
    """HIL-RST-02: software reset reasons through BKP4R.

    Requirements: BM-RST-02.

    Bench setup:
        Board only. The main-returned case flashes the main_return image
        (BM_ELF_MAIN_RETURN), which resets in a loop, and reads BKP4R
        through OpenOCD; test_agent is flashed back afterwards.

    Procedure:
        crash: FAULT_INJECT udf. assert: FAULT_INJECT assert_main. host:
        RESET. After the reboot GET_INFO reports cause SOFTWARE and the
        sw_reason byte from BKP4R.
        main_returned: flash main_return, let it run 1 s, halt, read RTC_BKP4R
        (0x40002860) low byte. Flash test_agent again.

    Expected values:
        sw_reason 1 (CRASH), 2 (ASSERT), 3 (HOST), 4 (MAIN_RETURNED).

    Pass criterion (spec 7.4): reason reported.
    """
    codes = {"crash": 1, "assert": 2, "host": 3, "main_returned": 4}
    if reason == "main_returned":
        img = benchlib.image("main_return")
        board.flash(img)
        time.sleep(1.0)
        out = board.ocd.run("halt", f"mdw 0x{RTC_BKP4R:08x}")
        val = int(out.split(f"0x{RTC_BKP4R:08x}:")[1].split()[0], 16)
        rec("bkp4r", f"0x{val:08x}")
        board.flash(benchlib.image("debug"))
        assert val & 0xFF == codes[reason]
        return
    m = board.mark()
    if reason == "crash":
        board.fault("udf")
    elif reason == "assert":
        board.fault("assert_main")
    else:
        board.request(benchlib.protocol.RESET, timeout=0.5)
    board.wait_boot(m, timeout=5.0)
    info = board.info()
    rec("reason", benchlib.SW_REASONS.get(info["sw_reason"], info["sw_reason"]), cause=info["reset_cause"])
    assert info["reset_cause"] == "SOFTWARE"
    assert info["sw_reason"] == codes[reason]


def test_hil_rtc_01_backup_access_init_and_lock(board, rec):
    """HIL-RTC-01: backup domain access and the RTC init sequence on silicon.

    Requirements: BM-RTC-01, BM-RTC-03.

    Bench setup:
        Board only (LSE fitted or not; GET_INFO says which source is used).

    Procedure:
        1. GET_INFO rtc_source; TEST_RUN rtc twice, 3 s apart: the seconds
           advance by 3 (plus or minus 1).
        2. TEST_RUN rtc_lock_check: reads RTC_ISR (INITF must be 0, outside
           init mode), then writes a different time to RTC_TR without the
           WPR key sequence and reads it back. Reply: INITF (1 byte), TR
           before, the value written, TR after (4 bytes each).

    Expected values:
        RTC running; INITF 0; TR unchanged by the unkeyed write (write
        protection active after init).

    Pass criterion (spec 7.4): RTC runs; registers locked after init.
    """
    src = board.info()["rtc_source"]
    _st, a = board.tr("rtc")
    time.sleep(3.0)
    _st, b = board.tr("rtc")
    secs = lambda x: x[0] * 3600 + x[1] * 60 + x[2]  # noqa: E731
    adv = (secs(b) - secs(a)) % 86400
    rec("rtc_source", src)
    rec("advance_in_3s", adv, "s")
    assert 2 <= adv <= 4
    _st, c = board.tr("rtc_lock_check")
    initf, tr_before, written, tr_after = struct.unpack("<BIII", c[:13])
    rec("initf", initf, tr_before=f"0x{tr_before:08x}", written=f"0x{written:08x}", tr_after=f"0x{tr_after:08x}")
    assert initf == 0
    assert tr_after != written, "unkeyed write reached RTC_TR"


def _rtc_datetime(b):
    h, mi, s = b[0], b[1], b[2]
    year = struct.unpack("<H", b[3:5])[0]
    return datetime.datetime(year if year > 100 else 2000 + year, b[5], b[6], h, mi, s)


def _rtc_edge(board):
    """Host time at which the RTC seconds field changes, and the new value."""
    _st, b = board.tr("rtc")
    first = _rtc_datetime(b)
    while True:
        _st, b = board.tr("rtc")
        t = time.time()
        now = _rtc_datetime(b)
        if now != first:
            return t, now


@pytest.mark.parametrize("mode", ["lsi_uncalibrated", "lsi_calibrated", "lse"])
def test_hil_rtc_02_drift_over_one_hour(board, rec, mode):
    """HIL-RTC-02: RTC drift over 1 hour for each clock configuration.

    Requirements: BM-RTC-02.

    Bench setup:
        Host clock disciplined by NTP (check with timedatectl). The LSE case
        needs the optional 32.768 kHz crystal fitted (BM_LSE_FITTED=1).
        Note the ambient temperature.

    Procedure:
        1. TEST_RUN rtc_config: source (1 LSE, 2 LSI) and calibration flag
           (PREDIV_S from the nominal 32 kHz, or from the measured LSI).
        2. Poll TEST_RUN rtc until the seconds field changes; note the host
           time of the change (resolution: one poll, a few ms).
        3. After 3600 s, catch the next change again.
        4. Drift = (RTC elapsed - host elapsed) / host elapsed.

    Expected values:
        LSI uncalibrated: anything from about -47 to +88 percent (17 to
        47 kHz against a nominal 32 kHz); LSI calibrated: within 0.5 percent
        at the calibration temperature (BM-RTC-02); LSE: tens of ppm.

    Pass criterion (spec 7.4): drift recorded in ppm for each.
    """
    if mode == "lse" and benchlib.env("BM_LSE_FITTED") != "1":
        pytest.skip("no LSE crystal fitted (set BM_LSE_FITTED=1)")
    src, cal = {"lsi_uncalibrated": (2, 0), "lsi_calibrated": (2, 1), "lse": (1, 0)}[mode]
    board.tr("rtc_config", bytes([src, cal]), timeout=3.0)
    t0, r0 = _rtc_edge(board)
    time.sleep(3600 - 2)
    t1, r1 = _rtc_edge(board)
    rtc_s = (r1 - r0).total_seconds()
    host_s = t1 - t0
    drift = (rtc_s - host_s) / host_s * 1e6
    rec(f"{mode}_drift", round(drift, 1), "ppm", host_s=round(host_s, 3), rtc_s=rtc_s)
    if mode == "lsi_calibrated":
        assert abs(drift) <= 5000


def test_hil_rtc_03_backup_sram_retention(board, rec):
    """HIL-RTC-03: backup SRAM across NRST and Standby, BRE on and off.

    Requirements: BM-RTC-07, BM-RTC-08.

    Bench setup:
        Board only.

    Procedure:
        1. TEST_RUN bkpsram_pattern op 3 (BRE on, wait for BRR), op 1 (write
           a known pattern to the spare test area), op 2 (check: reply words
           matching and words checked).
        2. NRST; op 2: intact.
        3. LOWPOWER Standby with RTC wake at 2 s; op 2: intact.
        4. Op 4 (BRE off), op 1, Standby again, op 2: lost.
        5. After the BRE-off Standby the boot must also have detected the
           crash and log areas as uninitialised (magic, version, CRC) and
           cleared them: TEST_RUN log_replay returns only this boot's records.
        6. Op 3 (BRE on again).

    Expected values:
        Pattern kept through NRST and Standby with BRE on; not kept in
        Standby with BRE off (the backup regulator is off, contents random).

    Pass criterion (spec 7.4): as specified.
    """
    def check():
        _st, b = board.tr("bkpsram_pattern", b"\x02")
        return struct.unpack("<II", b[:8])

    board.tr("bkpsram_pattern", b"\x03")
    board.tr("bkpsram_pattern", b"\x01")
    ok, total = check()
    assert ok == total > 0
    board.pin_reset()
    ok, total = check()
    rec("after_nrst", ok, of=total)
    assert ok == total
    m = board.mark()
    board.lowpower(3, WAKE_RTC, 2)
    board.wait_boot(m, timeout=8.0)
    ok, total = check()
    rec("after_standby_bre_on", ok, of=total)
    assert ok == total
    board.tr("bkpsram_pattern", b"\x04")
    board.tr("bkpsram_pattern", b"\x01")
    m = board.mark()
    board.lowpower(3, WAKE_RTC, 2)
    board.wait_boot(m, timeout=8.0)
    ok, total = check()
    rec("after_standby_bre_off", ok, of=total)
    assert ok < total
    _st, b = board.tr("log_replay")
    rec("log_records_after_loss", struct.unpack("<I", b[:4])[0])
    board.tr("bkpsram_pattern", b"\x03")


def _hold(board, name, args, seconds):
    """Run a blocking TEST_RUN in a thread; returns (thread, result dict)."""
    res = {}

    def run():
        res["reply"] = board.tr(name, args, timeout=seconds + 10.0)

    t = threading.Thread(target=run)
    t.start()
    time.sleep(1.0)
    return t, res


@pytest.mark.power
@pytest.mark.parametrize("build", ["debug", pytest.param("release", marks=pytest.mark.image("release"))])
def test_hil_pwr_01_sleep_vs_run_pins_and_dbgmcu(board, operator, meter, rec, build):
    """HIL-PWR-01: Sleep (WFI) cuts current against Run; pins analog; DBGMCU.

    Requirements: BM-GPIO-03, BM-PWR-01, BM-PWR-06.

    Bench setup:
        JP1 removed, meter (mA range) in series. Board power-cycled since the
        last debugger attach. The release case uses the fw-release image.

    Procedure (debug image):
        1. TEST_RUN pwr_audit: MODER of ports A to I, the AHB1/APB1/APB2
           clock enables and DBGMCU_CR. Every pin not in the board pin table
           (bsp/board/mb997.c), not SWD and not an oscillator pin must read
           analog (MODER 0b11).
        2. TEST_RUN run_hold 20 s (busy loop at 168 MHz, no WFI): read the
           meter.
        3. TEST_RUN sleep_hold 20 s (WFI, woken by the 1 ms tick and back to
           sleep): read the meter.
    Procedure (release image):
        4. GET_INFO dbgmcu_cr: DBG_SLEEP, DBG_STOP and DBG_STANDBY (bits 0 to
           2) clear.

    Expected values (DS8626 typical, 25 degC): Run at 168 MHz 40 mA
    (peripherals off) to 87 mA (all on); Sleep 12 to 59 mA. Measured values
    sit between the bounds depending on the clocks enabled.

    Pass criterion (spec 7.4): current values recorded (Sleep below Run);
    unused pins analog; DBGMCU bits clear in release.
    """
    if build == "release":
        info = board.info()
        if "dbgmcu_cr" not in info:
            pytest.fail(f"GET_INFO has no DBGMCU_CR field yet (see {benchlib.README})")
        rec("release_dbgmcu_cr", f"0x{info['dbgmcu_cr']:08x}")
        assert info["dbgmcu_cr"] & 0x7 == 0
        return
    _st, b = board.tr("pwr_audit")
    moder = struct.unpack("<9I", b[:36])
    dbg = struct.unpack("<I", b[48:52])[0]
    rec("moder", [f"0x{v:08x}" for v in moder], dbgmcu_cr=f"0x{dbg:08x}")
    used = _used_pins()
    for p, v in enumerate(moder):
        for pin in range(16):
            port = "ABCDEFGHI"[p]
            if (port, pin) in used:
                continue
            assert (v >> (2 * pin)) & 3 == 3, f"P{port}{pin} is not analog"
    t, _ = _hold(board, "run_hold", struct.pack("<I", 20), 20)
    run_ma = meter.read("run_168mhz_idle", "mA", "Run, busy loop at 168 MHz", meter_range=None)
    t.join()
    t, _ = _hold(board, "sleep_hold", struct.pack("<I", 20), 20)
    sleep_ma = meter.read("sleep_168mhz", "mA", "Sleep, WFI with the 1 ms tick")
    t.join()
    rec("run_vs_ds", run_ma, "mA", ds_typ=f"{DS['run_168_all_off_ma']} to {DS['run_168_all_on_ma']}")
    rec("sleep_vs_ds", sleep_ma, "mA", ds_typ=f"{DS['sleep_168_off_ma']} to {DS['sleep_168_on_ma']}")
    assert sleep_ma < run_ma


def _used_pins():
    """(port letter, pin) pairs named in the board pin table, plus SWD and
    the HSE and LSE oscillator pins (PH0, PH1, PC14, PC15), which the
    oscillators own whatever MODER says."""
    import re

    text = (benchlib.ROOT / "bsp" / "board" / "mb997.c").read_text()
    used = {("A", 13), ("A", 14), ("H", 0), ("H", 1), ("C", 14), ("C", 15)}
    for port, pin in re.findall(r"BM_PORT_([A-I]),\s*(\d+)U", text):
        used.add((port, int(pin)))
    return used


@pytest.mark.la
def test_hil_pwr_02_stop_rtc_wake_clocks_rtc_uart(board, la, rec):
    """HIL-PWR-02: Stop entry, RTC wake after 5 s, clocks and RTC restored.

    Requirements: BM-CLK-07, BM-UART-06, BM-RTC-04, BM-RTC-06, BM-PWR-02.

    Bench setup:
        Analyzer D0 on PA2 (USART2 TX), to see the last byte before Stop.

    Procedure:
        1. TEST_RUN rtc: time before.
        2. TEST_RUN log_flood (fills the TX ring with log records), then at
           once LOWPOWER Stop with the RTC wake-up at 5 s. bm_pwr_stop()
           flushes the UART (ring empty and TC set) before WFI.
        3. Capture PA2 at 12 MS/s for 8 s during the sequence and decode
           UART at 115200: no framing error at the end of the burst.
        4. Host side: every byte received before the Stop decodes as whole
           frames (no partial frame, FrameReader errors 0).
        5. Reply after the wake: source RTC; host time from request to reply
           about 5 s. GET_INFO clock HSE. TEST_RUN rtc: time advanced by the
           host's elapsed time, plus or minus 1 s (RSF resynchronised, not a
           stale shadow value).

    Expected values:
        Wake at 5 s (plus the restore time); no truncated byte; RTC correct.

    Pass criterion (spec 7.4): wake on time; no truncated UART bytes; correct
    time read.
    """
    _st, a = board.tr("rtc")
    proc, cap = la.start(rec.path("stop-uart.sr"), "12m", time_ms=8000)
    time.sleep(1.0)
    m = board.mark()
    board.tr("log_flood")
    t0 = time.monotonic()
    st, body = board.lowpower(2, WAKE_RTC, 5, timeout=10.0)
    dt = time.monotonic() - t0
    la.finish(proc)
    _st, b = board.tr("rtc")
    rtc_adv = ((b[0] - a[0]) * 3600 + (b[1] - a[1]) * 60 + (b[2] - a[2])) % 86400
    reader = benchlib.framing.FrameReader()
    reader.feed(board.received_since(m))
    errs = [ln for ln in cap.decode("uart:rx=D0:baudrate=115200", "uart=rx-warning") if ln.strip()]
    rec("wake_after", round(dt, 3), "s")
    rec("rtc_advance", rtc_adv, "s")
    rec("host_frame_errors", reader.errors)
    rec("analyzer_uart_warnings", len(errs))
    assert st == 0 and body[0] & WAKE_RTC
    assert 4.8 <= dt <= 6.0
    assert board.info()["clock"].startswith("HSE")
    assert abs(rtc_adv - dt) <= 2.0
    assert reader.errors == 0 and not errs


def test_hil_pwr_03_stop_wake_from_each_source(board, operator, rec):
    """HIL-PWR-03: Stop wake from the RTC, accelerometer motion, UART RX edge.

    Requirements: BM-PWR-03.

    Bench setup:
        Board on the bench; the operator taps it for the motion case.

    Procedure:
        1. RTC: LOWPOWER Stop, mask RTC, 2 s. Reply source RTC.
        2. Accelerometer: mask ACC only (motion wake on PE1, EXTI 1, with
           the threshold set by enable_motion_wake). The operator taps the
           board. Reply source ACC.
        3. UART: mask UART only (PA3 RX line edge on EXTI 3, configured
           before entry). 1 s later the host sends a single 0x00 byte (a
           frame delimiter, harmless to the decoder). Reply source UART.

    Expected values:
        Each wake identified by its own source bit.

    Pass criterion (spec 7.4): each source wakes and is identified.
    """
    st, b = board.lowpower(2, WAKE_RTC, 2)
    rec("rtc_source_bits", b[0] if b else None)
    assert st == 0 and b[0] & WAKE_RTC

    res = {}
    t = threading.Thread(target=lambda: res.setdefault("r", board.lowpower(2, WAKE_ACC, 0, timeout=60.0)))
    t.start()
    operator.do("Tap the board firmly once.")
    t.join()
    st, b = res["r"]
    rec("acc_source_bits", b[0] if b else None)
    assert st == 0 and b[0] & WAKE_ACC

    timer = threading.Timer(1.0, lambda: board.client.port.write(b"\x00"))
    timer.start()
    st, b = board.lowpower(2, WAKE_UART, 0, timeout=10.0)
    rec("uart_source_bits", b[0] if b else None)
    assert st == 0 and b[0] & WAKE_UART


def test_hil_pwr_03_can_wake_on_time_shared_exti0(board, can_peer, rec):
    """HIL-PWR-03 step 4: Stop wake from CAN1 RX on the time-shared EXTI 0.

    Requirements: BM-PWR-03.

    Bench setup:
        The CAN bench of HIL-CAN-01: board and peer (BM_PORT_PEER) on a
        terminated bus at 500 kbit/s, no third node.

    Procedure:
        1. TEST_RUN acc_sample on the board: the data-ready sample counter.
        2. LOWPOWER Stop on the board with only the CAN source (mask 0x20).
           bm_pwr_stop lends EXTI 0 from the accelerometer INT1 (PE0) to
           CAN1 RX (PD0, falling edge) for the Stop.
        3. 1 s later the peer sends standard frame 0x123, data 01 02 03 04.
        4. The reply names the source; poll the board's CAN ring; read the
           peer's CAN statistics.
        5. TEST_RUN acc_sample again 0.5 s later.

    Expected values:
        Reply source CAN (bit 5). The start-of-frame edge of the first
        transmission wakes the core, but bxCAN has no clock until the clock
        tree is restored (RM0090: in Stop all 1.2 V domain clocks are
        stopped), so that transmission is not acknowledged by the board and
        is lost to it. The peer is the only other node, so it sees an ACK
        error and retransmits (MCR NART = 0; RM0090 bxCAN "Transmission
        handling", automatic retransmission), each failed attempt adding 8
        to its TEC (CAN error confinement); once the board's bxCAN has
        synchronised again (11 recessive bits, RM0090 bxCAN "Bit timing"),
        a retransmission is acknowledged and received: frame 0x123 arrives
        exactly once with its data and FMI. The peer's TEC stays below the
        error passive limit of 128. After the wake, EXTI 0 is the
        accelerometer's again: the data-ready counter keeps counting at
        100 Hz (about 50 samples in 0.5 s).

    Pass criterion: wake source CAN; the frame received once and intact;
    data ready resumes.
    """
    board.can_poll()
    can_peer.can_poll()
    _st, a0 = board.tr("acc_sample")
    n0 = struct.unpack("<I", a0[:4])[0]
    tec0 = can_peer.stats_named()["can"]["tec"]
    timer = threading.Timer(1.0, lambda: can_peer.can_send(0x123, bytes([1, 2, 3, 4])))
    timer.start()
    st, b = board.lowpower(2, WAKE_CAN, 0, timeout=10.0)
    timer.join()
    rec("can_source_bits", b[0] if b else None)
    assert st == 0 and b[0] & WAKE_CAN
    time.sleep(0.1)
    got = [g for g in board.can_poll() if g[0] == 0x123]
    tec1 = can_peer.stats_named()["can"]["tec"]
    rec("can_frames_after_wake", [(hex(g[0]), g[5].hex()) for g in got], peer_tec_before=tec0, peer_tec_after=tec1)
    assert len(got) == 1 and got[0][5] == bytes([1, 2, 3, 4])
    assert tec1 < 128
    time.sleep(0.5)
    _st, a1 = board.tr("acc_sample")
    n1 = struct.unpack("<I", a1[:4])[0]
    rec("acc_samples_after_wake", n1 - n0)
    assert n1 > n0


def test_hil_pwr_04_standby_wkup_and_rtc_100_cycles(board, operator, rec):
    """HIL-PWR-04: Standby with WKUP and RTC armed together, 100 cycles.

    Requirements: BM-PWR-04, BM-PWR-05.

    Bench setup:
        Board only; the operator presses B1 (PA0, WKUP) for the last cycles.

    Procedure:
        1. 100 times: LOWPOWER Standby with RTC and WKUP armed, RTC wake at
           2 s (bm_pwr_standby disables all sources, clears WUF and the RTC
           flags, re-enables both, then WFI: the errata order for several
           wake sources). Wait for the banner; GET_INFO cause STANDBY_WAKE
           (SBF seen and cleared with CSBF at boot).
        2. 3 more cycles with the RTC wake at 60 s; the operator presses B1
           within 10 s; the board must wake well before 60 s.

    Expected values:
        103 wakes, each reported as STANDBY_WAKE; no cycle needs more than
        the RTC period plus the boot time.

    Pass criterion (spec 7.4): 100 wakes, none missed.
    """
    missed = 0
    for i in range(100):
        m = board.mark()
        board.lowpower(3, WAKE_RTC | WAKE_WKUP_PIN, 2)
        try:
            board.wait_boot(m, timeout=6.0)
            if board.info()["reset_cause"] != "STANDBY_WAKE":
                missed += 1
        except AssertionError:
            missed += 1
            board.pin_reset()
    rec("rtc_cycles_missed", missed, of=100)
    for i in range(3):
        m = board.mark()
        t0 = time.monotonic()
        board.lowpower(3, WAKE_RTC | WAKE_WKUP_PIN, 60)
        operator.do("Press the blue user button B1 once.")
        board.wait_boot(m, timeout=60.0)
        dt = time.monotonic() - t0
        rec(f"wkup_cycle_{i}", round(dt, 1), "s")
        assert dt < 50 and board.info()["reset_cause"] == "STANDBY_WAKE"
    assert missed == 0


@pytest.mark.power
def test_hil_pwr_05_current_table(board, operator, meter, ambient, rec):
    """HIL-PWR-05: the current table, Run to Standby, against DS8626 typical.

    Requirements: BM-PWR-07.

    Bench setup:
        JP1 removed and the meter in series (IDD of the MCU only, UM1472).
        Board power-cycled since the last debugger attach (DBGMCU bits clear).
        uA range for Standby, mA range otherwise; let each reading settle
        for 5 s. Record the meter model and the burden voltage of the range
        used (a high-burden uA range can brown the MCU out on wake).

    Procedure:
        1. Run: TEST_RUN run_hold 30 s.
        2. Sleep: TEST_RUN sleep_hold 30 s.
        3. Stop, four combinations: TEST_RUN stop_hold with LPDS 0/1 and
           FPDS 0/1, 30 s, RTC wake.
        4. Standby with backup SRAM retention on, then off
           (bkpsram_pattern op 3 / op 4 first): LOWPOWER Standby, RTC wake
           at 30 s.
        5. Write the table (mode, measured, DS8626 typical, method, range,
           temperature) to the test log; copy it into
           docs/power/measurements.md.

    Expected values (DS8626 typical at 25 degC, docs/hw/ds8626-values.md):
        Run 40 to 87 mA; Sleep 12 to 59 mA; Stop main regulator 0.45 mA
        (flash in Stop) and 0.40 mA (flash deep power-down); Stop low-power
        regulator 0.31 and 0.28 mA; Standby with backup SRAM on 4.0 uA, off
        3.3 uA (LSE and RTC on; with the LSI the RTC figure differs slightly).

    Pass criterion (spec 7.4): table filled with method, meter range,
    temperature, and DS8626 typical alongside.
    """
    rows = []

    def measure(label, ds, unit, start):
        t = start()
        v = meter.read(label, unit, f"Mode: {label}")
        rows.append((label, v, unit, ds))
        if t:
            t.join()

    measure("run_168mhz", f"{DS['run_168_all_off_ma']} to {DS['run_168_all_on_ma']}", "mA",
            lambda: _hold(board, "run_hold", struct.pack("<I", 30), 30)[0])
    measure("sleep_168mhz", f"{DS['sleep_168_off_ma']} to {DS['sleep_168_on_ma']}", "mA",
            lambda: _hold(board, "sleep_hold", struct.pack("<I", 30), 30)[0])
    for lpds, fpds, key in ((0, 0, "stop_mr_flash_stop_ma"), (0, 1, "stop_mr_flash_pd_ma"),
                            (1, 0, "stop_lp_flash_stop_ma"), (1, 1, "stop_lp_flash_pd_ma")):
        measure(f"stop_lpds{lpds}_fpds{fpds}", DS[key], "mA",
                lambda lpds=lpds, fpds=fpds: _hold(board, "stop_hold", struct.pack("<BBIB", lpds, fpds, 30, 0),
                                                   30)[0])
    for op, key, label in ((3, "standby_bkp_on_rtc_on_ua", "standby_bre_on"),
                           (4, "standby_bkp_off_rtc_on_ua", "standby_bre_off")):
        board.tr("bkpsram_pattern", bytes([op]))
        m = board.mark()
        board.lowpower(3, WAKE_RTC, 30)
        measure(label, DS[key], "uA", lambda: None)
        board.wait_boot(m, timeout=40.0)
    board.tr("bkpsram_pattern", b"\x03")
    lines = ["| Mode | Measured | Unit | DS8626 typical | Ambient degC |", "|---|---:|---|---|---:|"]
    lines += [f"| {r[0]} | {r[1]} | {r[2]} | {r[3]} | {ambient} |" for r in rows]
    rec.path("current-table.md").write_text("\n".join(lines) + "\n")
    rec("rows", len(rows))
    assert len(rows) == 8
