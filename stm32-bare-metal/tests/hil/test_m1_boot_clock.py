# SPDX-License-Identifier: Apache-2.0
"""Milestone M1 hardware tests: boot, clock tree, GPIO (spec 7.4, 8a M1 Mh).

Analyzer channels for this file (default wiring is in tests/hil/README.md):
D4 = PA8 (MCO1) or TP0 (PE7), D5 = PD12 (TIM4 CH1) or TP1 (PE8),
D7 = NRST (P1 header) for the startup-time capture.
"""
import struct
import time

import pytest

from benchlib import pct, ppm

pytestmark = [pytest.mark.hil]


@pytest.mark.la
def test_hil_boot_01_banner_rev_id_startup_time(board, la, rec):
    """HIL-BOOT-01: boot to banner, silicon REV_ID logged, reset-to-main time.

    Requirements: BM-STA-03, BM-STA-05.

    Bench setup:
        CP2102 on PA2/PA3 (BM_PORT). Analyzer D7 on the NRST pin of header P1,
        D4 on TP0 (PE7), ground to board GND. ST-LINK USB connected.

    Procedure:
        1. Pulse NRST through the ST-LINK and wait for the boot banner.
        2. Check the banner text and read GET_INFO: DEV_ID and REV_ID.
        3. Arm the boot trace (TEST_RUN boot_trace): on the next boot the
           firmware sets TP0 high on the first instruction of main().
        4. Start a 24 MS/s capture triggered on NRST rising, pulse NRST again.
        5. Measure NRST rising edge to TP0 rising edge.

    Expected values:
        Banner "stm32-bare-metal <version> build <id> dev 413 rev <rev> ...".
        DEV_ID 0x413 (STM32F405/407). REV_ID one of 0x1000 (A), 0x1001 (Z),
        0x1003 (1), 0x1007 (2), 0x100F (Y or 4), 0x101F (5 or 6). The startup
        time covers the reset sequence, the .data/.bss copy, the 8 KB stack
        paint and bm_clock_init() (HSE start-up is the largest part).

    Pass criterion (spec 7.4): banner seen; REV_ID recorded; time recorded.
    """
    line = board.pin_reset()
    assert line and line.startswith("stm32-bare-metal "), f"no banner after NRST: {line!r}"
    info = board.info()
    rec("dev_id", f"0x{info['dev_id']:03x}")
    rec("rev_id", f"0x{info['rev_id']:04x}", revision=info["revision"])
    rec("banner", line)
    assert info["dev_id"] == 0x413, "not an STM32F405/407 (DEV_ID 0x413)"
    assert f"rev {info['rev_id']:04x}" in line, "banner and GET_INFO disagree on REV_ID"

    board.tr("boot_trace", b"\x01")
    proc, cap = la.start(rec.path("boot.sr"), "24m", time_ms=500, trigger="D7=r")
    time.sleep(1.5)  # let sigrok-cli arm the trigger
    board.ocd.reset()
    la.finish(proc)
    delays = cap.delays_s(7, 4)
    assert delays, "TP0 never rose after NRST"
    rec("reset_to_main", round(delays[0] * 1e6, 1), "us", resolution_ns=round(cap.sample_ns, 1))


@pytest.mark.la
def test_hil_clk_01_tim4_1khz_and_mco1(board, la, rec):
    """HIL-CLK-01: 1 kHz TIM4 output and MCO1 (HSE / 5) on the analyzer.

    Requirements: BM-CLK-01, BM-CLK-06.

    Bench setup:
        Analyzer D4 on PA8 (MCO1), D5 on PD12 (TIM4 CH1, green LED LD4).
        Ground to board GND.

    Procedure:
        1. Check GET_INFO reports the HSE clock (not the HSI fallback).
        2. PWM_SET channel 1 to 1000 Hz, 50 percent.
        3. Enable MCO1 = HSE / 5 on PA8 (TEST_RUN mco1, argument 1).
        4. Capture 200 ms at 24 MS/s; measure both frequencies from the
           first to the last rising edge.

    Expected values:
        PD12 1000.000 Hz (84 MHz timer clock, exact PSC/ARR).
        PA8 1.600000 MHz (8 MHz crystal / 5).

    Pass criterion (spec 7.4): 1 kHz within 0.01 percent (crystal
    tolerance); MCO within the analyzer's resolution, taken here as two
    samples over the measured span plus 100 ppm (the analyzer's own crystal
    and the board's 8 MHz crystal).
    """
    info = board.info()
    assert info["clock"].startswith("HSE"), f"clock is {info['clock']}"
    board.pwm(1, 1000, 500)
    board.tr("mco1", b"\x01")
    cap = la.capture(rec.path("clk.sr"), "24m", time_ms=200)
    f_tim = cap.frequency(5)
    f_mco = cap.frequency(4)
    rec("tim4_ch1_hz", round(f_tim, 4), "Hz", error_ppm=round(ppm(f_tim, 1000.0), 1))
    rec("mco1_hz", round(f_mco, 1), "Hz", error_ppm=round(ppm(f_mco, 1.6e6), 1))
    assert abs(pct(f_tim, 1000.0)) <= 0.01
    span = cap.edges(4)[-1] - cap.edges(4)[0]
    tol_ppm = 100.0 + 2.0 / span * 1e6
    assert abs(ppm(f_mco, 1.6e6)) <= tol_ppm, f"MCO1 {f_mco:.1f} Hz outside {tol_ppm:.0f} ppm"


@pytest.mark.la
def test_hil_clk_02_clock_restored_after_stop(board, la, rec):
    """HIL-CLK-02: the same 1 kHz TIM4 output before and after a Stop wake.

    Requirements: BM-CLK-07.

    Bench setup:
        Analyzer D5 on PD12 (TIM4 CH1). Board on USB power.

    Procedure:
        1. PWM_SET channel 1 to 1000 Hz, 50 percent; capture 200 ms.
        2. LOWPOWER Stop with the RTC wake-up timer at 2 s. The firmware wakes
           on HSI, calls bm_clock_restore_after_stop() and replies with the
           wake source.
        3. Check GET_INFO still reports HSE; capture 200 ms again.

    Expected values:
        Wake source RTC. Both frequencies 1000 Hz. A wake that left SYSCLK on
        HSI (16 MHz) would show a timer clock five times slower.

    Pass criterion (spec 7.4): frequency equal before and after (within
    10 ppm, which is a few analyzer samples over the span).
    """
    board.pwm(1, 1000, 500)
    before = la.capture(rec.path("before.sr"), "24m", time_ms=200).frequency(5)
    st, body = board.lowpower(2, 0x01, 2)
    assert st == 0 and body and body[0] & 0x01, f"Stop wake: status {st}, source {body.hex()}"
    assert board.info()["clock"].startswith("HSE")
    after = la.capture(rec.path("after.sr"), "24m", time_ms=200).frequency(5)
    rec("before_hz", round(before, 4), "Hz")
    rec("after_hz", round(after, 4), "Hz")
    assert abs(ppm(after, before)) <= 10.0


@pytest.mark.la
def test_hil_gpio_01_bsrr_main_and_isr_and_lckr(board, la, rec):
    """HIL-GPIO-01: BSRR writes from main and an ISR on one port; LCKR holds.

    Requirements: BM-GPIO-02, BM-GPIO-04.

    Bench setup:
        Analyzer D4 on TP0 (PE7), D5 on TP1 (PE8). Both pins are on GPIOE,
        so a read-modify-write of ODR in either context would corrupt the
        other pin.

    Procedure:
        1. TEST_RUN gpio_toggle_stress with 1,000,000 toggles: main toggles
           TP0 through BSRR while a timer ISR toggles TP1 through BSRR. The
           firmware counts every time a pin read back differs from the level
           it wrote. Capture 2 s at 24 MS/s during the run.
        2. Count edges on both channels and look for pulses shorter than one
           toggle period (a glitch).
        3. TEST_RUN gpio_lock: lock PE10 (TP3) with the LCKR key sequence;
           check the returned LCKR has LCKK (bit 16) and bit 10 set.
        4. TEST_RUN gpio_lock_probe: try to change PE10 MODER and read back.

    Expected values:
        Firmware mismatch count 0; analyzer edge counts equal the toggles the
        firmware reports for each pin; no pulse shorter than 2 samples.
        MODER of PE10 unchanged after the test write.

    Pass criterion (spec 7.4): 1 million toggles, no glitch seen by the
    analyzer; LCKR lock holds against a test write.
    """
    proc, cap = la.start(rec.path("toggle.sr"), "24m", time_ms=2000)
    time.sleep(1.0)
    _st, body = board.tr("gpio_toggle_stress", struct.pack("<I", 1_000_000), timeout=10.0)
    la.finish(proc)
    main_toggles, isr_toggles, mismatches = struct.unpack("<III", body[:12])
    rec("main_toggles", main_toggles)
    rec("isr_toggles", isr_toggles)
    rec("firmware_mismatches", mismatches)
    assert main_toggles >= 1_000_000
    assert mismatches == 0
    for ch, expected in ((4, main_toggles), (5, isr_toggles)):
        edges = len(cap.edges(ch, "both"))
        glitches = cap.glitches(ch, 2 * cap.sample_ns * 1e-9)
        rec(f"d{ch}_edges", edges)
        rec(f"d{ch}_glitches", len(glitches))
        assert not glitches, f"D{ch}: {len(glitches)} pulses shorter than 2 samples"
        assert edges >= expected - 2, f"D{ch}: {edges} edges for {expected} toggles (capture window too short?)"

    _st, body = board.tr("gpio_lock")
    lckr = struct.unpack("<I", body[1:5])[0]
    rec("lckr", f"0x{lckr:08x}")
    assert lckr & (1 << 16) and lckr & (1 << 10)
    _st, body = board.tr("gpio_lock_probe")
    moder_before, moder_after = struct.unpack("<II", body[:8])
    rec("moder_before", f"0x{moder_before:08x}")
    rec("moder_after", f"0x{moder_after:08x}")
    assert moder_before == moder_after, "PE10 MODER changed after the lock"
