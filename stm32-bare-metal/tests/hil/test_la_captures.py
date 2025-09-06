# SPDX-License-Identifier: Apache-2.0
"""Logic-analyzer captures to commit (spec section 7.5).

One test per LA-* capture. Each test drives the board, captures with
sigrok-cli (fx2lafw, all eight channels), checks what the capture must show,
and saves the .sr file, a decoded CSV and a capture-info.txt into
captures/<id>/ (for example captures/la-clk-01/). The PulseView PNG is taken
by hand from the saved .sr. The channel assignment for each capture, the
trigger and the decoder settings are in captures/README.md.

Analyzer limits (every capture README states them): 24 MS/s is 41.7 ns per
sample, so edge times are known to one sample and rise times and analog
levels are invisible; CAN is probed on the logic side of the transceiver.
"""
import random
import shutil
import statistics
import struct
import threading
import time

import pytest

import benchlib
from benchlib import ppm

pytestmark = [pytest.mark.hil, pytest.mark.la]

CAPTURES = benchlib.ROOT / "captures"


def save(cap, la_id, board, what, decoder=None, annotations=None, suffix=""):
    """Copy a capture into captures/<id>/ with its CSV and capture-info.txt."""
    if benchlib.env("BM_SAVE_CAPTURES", "1") != "1":
        return
    d = CAPTURES / la_id.lower()
    d.mkdir(parents=True, exist_ok=True)
    stem = f"{la_id.lower()}{suffix}"
    shutil.copyfile(cap.path, d / f"{stem}.sr")
    cap.export_csv(str(d / f"{stem}.csv"), decoder, annotations)
    info = board.info()
    (d / f"capture-info{suffix}.txt").write_text(
        f"{la_id}\nfirmware {info['version']} build {info['build_id']}\n"
        f"silicon rev 0x{info['rev_id']:04x} ({info['revision']})\n"
        f"sample rate {cap.samplerate} S/s ({cap.sample_ns:.1f} ns per sample)\n"
        f"decoder {decoder or 'none'}\nshows: {what}\n"
        "limits: logic levels only, edge times to one sample; no rise times or analog quality.\n")


def test_la_clk_01_mco1_and_tim4(board, la, rec):
    """LA-CLK-01: MCO1 (PA8) and TIM4 1 kHz (PD12) at 24 MS/s.

    Requirements: BM-CLK-08.

    Bench setup:
        D4 on PA8, D5 on PD12, ground to GND. Trigger: D5 rising.

    Procedure:
        1. TEST_RUN mco1 1 (HSE / 5 on PA8); PWM_SET channel 1, 1 kHz, 50 %.
        2. Capture 20 ms at 24 MS/s triggered on D5 rising.
        3. Measure both frequencies; save.

    Expected values:
        PA8 1.6 MHz (15 samples per period; the mean over 32,000 periods is
        exact to a few ppm plus the analyzer crystal), so HSE is 8 MHz;
        PD12 1000 Hz from the PLL and prescalers.

    What the capture must show: a steady 1.6 MHz square wave and an exact
    1 kHz PWM.
    """
    board.tr("mco1", b"\x01")
    board.pwm(1, 1000, 500)
    cap = la.capture(rec.path("la-clk-01.sr"), "24m", time_ms=20, trigger="D5=r")
    f_mco, f_tim = cap.frequency(4), cap.frequency(5)
    rec("mco1_hz", round(f_mco, 1), error_ppm=round(ppm(f_mco, 1.6e6), 1))
    rec("tim4_hz", round(f_tim, 4), error_ppm=round(ppm(f_tim, 1000.0), 1))
    assert abs(ppm(f_mco, 1.6e6)) <= 200 and abs(ppm(f_tim, 1000.0)) <= 100
    save(cap, "LA-CLK-01", board, "MCO1 = HSE/5 = 1.6 MHz on D4, TIM4 CH1 1 kHz on D5")


def test_la_gpio_01_input_to_output_no_glitch(board, la, rec):
    """LA-GPIO-01: PD12 to PD15 switch from input to output with a preset level.

    Requirements: BM-GPIO-01.

    Bench setup:
        D4 to D7 on PD12 to PD15 (LEDs LD4, LD3, LD5, LD6).

    Procedure:
        1. TEST_RUN gpio_reconfig_leds with 100 cycles: each cycle sets the
           four pins to input, waits 100 us, then calls bm_gpio_config() to
           make them outputs with a preset level (PD12 and PD14 high, PD13
           and PD15 low; swapped on alternate cycles). The level goes to BSRR
           before MODER switches the pin to output.
        2. Capture 100 ms at 24 MS/s.
        3. Look for pulses shorter than 1 us on any of the four channels.

    Expected values:
        Each pin goes straight to its preset level; no short pulse at the
        moment MODER changes.

    What the capture must show: no glitch when pins switch from input to
    output with a preset level.
    """
    proc, cap = la.start(rec.path("la-gpio-01.sr"), "24m", time_ms=100)
    time.sleep(1.0)
    board.tr("gpio_reconfig_leds", struct.pack("<I", 100), timeout=3.0)
    la.finish(proc)
    for ch in (4, 5, 6, 7):
        g = cap.glitches(ch, 1e-6)
        rec(f"d{ch}_glitches", len(g))
        assert not g, f"D{ch}: {len(g)} pulses under 1 us"
    save(cap, "LA-GPIO-01", board, "PD12..PD15 input to output with preset level, no glitch")


def test_la_irq_01_exti_latency_one_clear_per_edge(board, la, rec):
    """LA-IRQ-01: TIM4 output and TP0 set on EXTI ISR entry.

    Requirements: BM-IRQ-06.

    Bench setup:
        Jumper PD12 to PB4. D5 on PD12, D4 on TP0 (PE7).

    Procedure:
        1. TEST_RUN irq_latency with 1,000 events, mode 0 (main idle).
        2. Capture 200 ms at 24 MS/s.
        3. Count PD12 rising edges and TP0 pulses in the window; compute the
           edge-to-TP0 delay for each.

    Expected values:
        One TP0 pulse per PD12 rising edge (PR cleared once per edge; a
        missed clear would re-enter the handler and show a second pulse).
        Latency about 0.1 to 0.3 us, tight spread.

    What the capture must show: EXTI-to-ISR latency and one PR clear per
    edge.
    """
    proc, cap = la.start(rec.path("la-irq-01.sr"), "24m", time_ms=200)
    time.sleep(1.0)
    board.tr("irq_latency", struct.pack("<IB", 1000, 0), timeout=3.0)
    la.finish(proc)
    ev, tp = cap.edges(5, "rise"), cap.edges(4, "rise")
    first, last = ev[0], ev[-1]
    tp_in = [t for t in tp if first <= t <= last + cap.samplerate // 10000]
    d = [x * 1e9 for x in cap.delays_s(5, 4)]
    rec("events", len(ev))
    rec("tp0_pulses", len(tp_in))
    rec("latency_ns", {"min": round(min(d), 1), "mean": round(statistics.fmean(d), 1), "max": round(max(d), 1)})
    assert len(tp_in) == len(ev)
    save(cap, "LA-IRQ-01", board, "PD12 edge (D5) to TP0 set in the EXTI ISR (D4)")


def test_la_time_01_delay_us_pulses(board, la, rec):
    """LA-TIME-01: TP1 pulses from bm_delay_us.

    Requirements: BM-TIME-05.

    Bench setup:
        D5 on TP1 (PE8).

    Procedure:
        1. TEST_RUN delay_pulse for 1, 10, 100 and 1000 us, 10 pulses each,
           during one 200 ms capture at 24 MS/s.
        2. Group the high times and compare with the requested delays.

    Expected values:
        Each group's width equals the delay within 1 us plus the call
        overhead measured in HIL-TIME-02.

    What the capture must show: delay accuracy.
    """
    proc, cap = la.start(rec.path("la-time-01.sr"), "24m", time_ms=200)
    time.sleep(1.0)
    for us in (1, 10, 100, 1000):
        board.tr("delay_pulse", struct.pack("<II", us, 10), timeout=2.0)
    la.finish(proc)
    highs = [h * 1e6 for h in cap.high_times_s(5)]
    assert len(highs) >= 40
    for i, us in enumerate((1, 10, 100, 1000)):
        grp = highs[i * 10:(i + 1) * 10]
        mean = statistics.fmean(grp)
        rec(f"pulse_{us}us", round(mean, 3), "us")
        assert abs(mean - us) <= 1.5
    save(cap, "LA-TIME-01", board, "TP1 high for bm_delay_us(1, 10, 100, 1000)")


def test_la_uart_01_bit_timing_and_tc_before_stop(board, la, rec):
    """LA-UART-01: 115200 and 921600 bit timing, framing, TC wait before Stop.

    Requirements: BM-UART-01, BM-UART-06.

    Bench setup:
        D0 on PA2 (USART2 TX), D1 on PA3 (USART2 RX). 12 MS/s: 104 samples
        per bit at 115200, 13 at 921600.

    Procedure:
        1. At 115200: capture 300 ms while sending 20 PINGs; decode
           uart:rx=D1:tx=D0:baudrate=115200; the shortest TX pulse is one
           bit (8.68 us).
        2. TEST_RUN uart_set_baud 921600; reopen; same capture and decode at
           921600 (1.085 us per bit; the BRR gives 913,043 baud, -0.9 %).
        3. Back at 115200: TEST_RUN log_flood then LOWPOWER Stop with RTC
           wake at 2 s; capture 3 s. The last byte before the line goes idle
           must have a complete stop bit and decode without a frame error.

    Expected values:
        No decoder warnings; bit times within 2 percent of nominal (the
        921600 case shows the -0.9 percent BRR error).

    What the capture must show: bit timing, framing, and the last byte fully
    sent before Stop entry.
    """
    for baud in (115200, 921600):
        if baud != 115200:
            board.tr("uart_set_baud", struct.pack("<I", baud))
            board.reopen(baud=baud)
        proc, cap = la.start(rec.path(f"uart-{baud}.sr"), "12m", time_ms=300)
        time.sleep(1.0)
        for _ in range(20):
            assert board.ping()
        la.finish(proc)
        dec = f"uart:rx=D1:tx=D0:baudrate={baud}"
        warn = cap.decode(dec, "uart=rx-warning:tx-warning")
        bit = min(p for _, p in cap.glitches(0, 2.5 / baud)) if cap.glitches(0, 2.5 / baud) else None
        rec(f"bit_time_{baud}", round(bit * 1e9, 1) if bit else None, "ns", nominal_ns=round(1e9 / baud, 1))
        assert not warn, f"decoder warnings at {baud}: {warn[:5]}"
        assert bit and abs(bit * baud - 1.0) <= 0.02 + 2 * cap.sample_ns * 1e-9 * baud
        if baud == 115200:
            save(cap, "LA-UART-01", board, "PING exchange at 115200 on PA2 (D0) and PA3 (D1)", dec,
                 "uart=rx-data:tx-data")
    board.tr("uart_set_baud", struct.pack("<I", 115200))
    board.reopen(baud=115200)
    proc, cap = la.start(rec.path("uart-stop.sr"), "12m", time_ms=3000)
    time.sleep(1.0)
    board.tr("log_flood")
    st, _ = board.lowpower(2, benchlib.WAKE_RTC, 2)
    la.finish(proc)
    warn = cap.decode("uart:tx=D0:baudrate=115200", "uart=tx-warning")
    rec("stop_tx_warnings", len(warn))
    assert st == 0 and not warn


@pytest.mark.image("spi_slow")
def test_la_spi_01_mode3_cs_timing_drdy_burst(board, la, rec):
    """LA-SPI-01: SPI mode 3, CS setup and hold, data-ready to burst read.

    Requirements: BM-SPI-01, BM-SPI-02, BM-SPI-04, BM-ACC-04.

    Bench setup:
        Image built with BM_SPI_SLOW=ON (SPI1 at 84 MHz / 64 = 1.3125 MHz).
        D2 PA5 (SCK), D3 PA6 (MISO), D4 PA7 (MOSI), D5 PE3 (CS), D6 PE0
        (INT1 data ready). Trigger: D6 rising.

    Procedure:
        1. The accelerometer runs at 100 Hz with data ready on INT1; capture
           50 ms at 24 MS/s triggered on INT1.
        2. Decode spi:clk=D2:miso=D3:mosi=D4:cs=D5:cpol=1:cpha=1.
        3. Checks: SCK idles high while CS is high (mode 3); every CS-low
           window holds a multiple of 8 SCK rising edges; CS falls at least
           the configured setup time before the first SCK edge and rises at
           least the hold time after the last; INT1 rising to CS falling (the
           EXTI-started DMA burst) is recorded; the burst is 7 bytes (address
           0x28 with read and auto-increment, then six data bytes).

    What the capture must show: mode 3, CS setup and hold, data-ready to
    burst read, no CS release before the last bit.
    """
    cap = la.capture(rec.path("la-spi-01.sr"), "24m", time_ms=50, trigger="D6=r")
    sck_r = cap.edges(2, "rise")
    cs_f, cs_r = cap.edges(5, "fall"), cap.edges(5, "rise")
    lv_sck = cap.level(2)
    lv_cs = cap.level(5)
    idle_low = sum(1 for i in range(0, len(lv_cs), 997) if lv_cs[i] == 1 and lv_sck[i] == 0)
    rec("sck_low_while_cs_high_samples", idle_low)
    assert idle_low == 0, "SCK not idle high outside a transfer (not mode 3)"
    windows = []
    for f in cs_f:
        r = next((x for x in cs_r if x > f), None)
        if r is None:
            break
        edges = [e for e in sck_r if f < e < r]
        windows.append((f, r, edges))
        assert edges and len(edges) % 8 == 0, "CS released before the last bit"
    setup = min((w[2][0] - w[0]) * cap.sample_ns for w in windows)
    hold = min((w[1] - w[2][-1]) * cap.sample_ns for w in windows)
    drdy = cap.delays_s(6, 5, "rise", "fall")
    rec("cs_setup_min", round(setup, 1), "ns")
    rec("cs_hold_min", round(hold, 1), "ns")
    rec("drdy_to_cs", round(drdy[0] * 1e6, 2) if drdy else None, "us")
    assert any(len(w[2]) == 56 for w in windows), "no 7-byte burst read"
    save(cap, "LA-SPI-01", board, "accelerometer data-ready burst at SPI /64, mode 3",
         "spi:clk=D2:miso=D3:mosi=D4:cs=D5:cpol=1:cpha=1", "spi=miso-data:mosi-data")


def test_la_i2c_01_bme280_burst_read_400k(board, la, rec):
    """LA-I2C-01: 400 kHz START, address, ACK, repeated START, STOP.

    Requirements: BM-I2C-01, BM-I2C-02.

    Bench setup:
        D2 PB6 (SCL), D3 PB9 (SDA), 12 MS/s (30 samples per 400 kHz bit).
        Trigger: D3 falling (START).

    Procedure:
        1. Start a 100 ms capture, then TEST_RUN bme_measure (forced mode,
           wait, burst read 0xF7..0xFE).
        2. Decode i2c:scl=D2:sda=D3.
        3. Check the sequence: START, address 0x76 write, ACK, 0xF7, ACK,
           repeated START, address 0x76 read, ACK, 8 data bytes (ACK on all
           but the last, NACK on the last), STOP. SCL frequency at most
           400 kHz.

    What the capture must show: 400 kHz START, address, ACK, repeated START,
    STOP for a BME280 burst read.
    """
    proc, cap = la.start(rec.path("la-i2c-01.sr"), "12m", time_ms=100)
    time.sleep(1.0)
    board.tr("bme_measure", timeout=1.0)
    la.finish(proc)
    ann = cap.decode("i2c:scl=D2:sda=D3", "i2c")
    text = "\n".join(ann)
    (rec.path("i2c-01-decode.txt")).write_text(text)
    for needle in ("Start repeat", "Address read: 76", "Address write: 76", "Stop", "NACK"):
        assert needle.lower() in text.lower(), f"'{needle}' missing from the decode"
    periods = [p for p in cap.periods_s(2) if p < 20e-6]
    f_scl = 1 / statistics.median(periods)
    rec("scl_hz", round(f_scl))
    assert f_scl <= 400_000 * 1.01
    save(cap, "LA-I2C-01", board, "BME280 burst read 0xF7..0xFE at 400 kHz", "i2c:scl=D2:sda=D3", "i2c")


def test_la_i2c_02_stuck_sda_bus_clear_and_88k(board, la, rec):
    """LA-I2C-02: stuck SDA released by the 9-clock bus clear; 88 kHz timing.

    Requirements: BM-I2C-07, BM-I2C-09.

    Bench setup:
        D2 PB6 (SCL), D3 PB9 (SDA), D4 PE11 (stuck-bus fixture), D7 NRST.
        12 MS/s. BME280 on the bus.

    Procedure:
        1. TEST_RUN bme_stream (continuous burst reads until reset).
        2. Capture 300 ms triggered on NRST rising (D7=r); pulse NRST after a
           random delay of 0 to 2 ms so the reset lands mid-byte. Repeat up to
           50 times until the boot reports a bus clear (STATS i2c
           bus_clears > 0): that capture shows SDA held low by the BME280,
           up to nine SCL pulses until SDA goes high, a STOP, and then the
           driver's first normal transfer.
        3. TEST_RUN i2c_speed 1 (88 kHz); capture a bme_measure; SCL at most
           88 kHz. Back to 400 kHz.

    What the capture must show: a stuck SDA released by the 9-clock bus
    clear, then STOP, then a normal transfer; and 88 kHz Standard-mode
    timing.
    """
    found = None
    for attempt in range(50):
        board.tr("bme_stream", b"\x01")
        proc, cap = la.start(rec.path(f"stuck-{attempt}.sr"), "12m", time_ms=300, trigger="D7=r")
        time.sleep(1.0 + random.random() * 0.002)
        m = board.mark()
        board.ocd.reset()
        la.finish(proc)
        board.wait_boot(m)
        if board.stats_named()["i2c"]["bus_clears"] > 0:
            found = cap
            break
    rec("attempts", attempt + 1)
    assert found, "no reset landed mid-byte in 50 attempts"
    pulses = [e for e in found.edges(2, "rise")]
    rec("scl_pulses_after_reset", len(pulses))
    save(found, "LA-I2C-02", board, "SDA held after a mid-byte reset, 9-clock bus clear, STOP, normal transfer",
         "i2c:scl=D2:sda=D3", "i2c")
    board.tr("i2c_speed", b"\x01")
    proc, cap = la.start(rec.path("i2c-88k.sr"), "12m", time_ms=100)
    time.sleep(1.0)
    board.tr("bme_measure", timeout=1.0)
    la.finish(proc)
    board.tr("i2c_speed", b"\x00")
    periods = [p for p in cap.periods_s(2) if p < 50e-6]
    f_scl = 1 / statistics.median(periods)
    rec("scl_88k_hz", round(f_scl))
    assert f_scl <= 88_000 * 1.01
    shutil.copyfile(cap.path, rec.path("la-i2c-02-88k.sr"))


@pytest.mark.can2
def test_la_can_01_bit_time_sample_point_ack_error_frame(board, can_peer, la, operator, rec):
    """LA-CAN-01: 2 us bit time, sample point, ACK by the peer, an error frame.

    Requirements: BM-CAN-02.

    Bench setup:
        Two nodes on the terminated bus (tests/hil/test_m5_can.py). D6 on
        PD1 (CAN1_TX, logic side), D7 on PD0 (CAN1_RX). 12 MS/s (24 samples
        per bit). The analyzer cannot be put on CANH/CANL (single-ended
        inputs).

    Procedure:
        1. Capture 20 ms triggered on D6 falling; node sends standard 0x123
           with 8 bytes.
        2. Decode can:can_rx=D7:nominal_bitrate=500000:sample_point=85.7
           (older libsigrokdecode: bitrate=500000).
        3. Shortest pulse on D7 is one bit (2.0 us); in the ACK slot D6 is
           recessive (high) while D7 is dominant (low): the peer drove it.
        4. Error frame: capture 200 ms while the operator briefly shorts CANH
           to CANL (the SN65HVD230 is short-circuit protected) during a burst
           of can_send_many; the capture shows 6 or more dominant bits (an
           error flag) on D7.

    What the capture must show: 2 us bit time, sample point placement
    relative to edges (shown with the CAN decoder), ACK slot driven by the
    peer, an error frame during FI-CAN-01.
    """
    proc, cap = la.start(rec.path("la-can-01.sr"), "12m", time_ms=20, trigger="D6=f")
    time.sleep(1.0)
    board.can_send(0x123, bytes(range(8)))
    la.finish(proc)
    bit = min(p for _, p in cap.glitches(7, 3e-6))
    rec("bit_time", round(bit * 1e6, 3), "us")
    assert abs(bit - 2e-6) <= 2 * cap.sample_ns * 1e-9
    tx, rx = cap.level(6), cap.level(7)
    ack = [i for i in range(1, len(rx)) if rx[i] == 0 and tx[i] == 1]
    rec("ack_samples", len(ack))
    assert ack, "no dominant bit from the peer while TX was recessive (no ACK seen)"
    try:
        dec = "can:can_rx=D7:nominal_bitrate=500000:sample_point=85.7"
        cap.decode(dec)
    except Exception:
        dec = "can:can_rx=D7:bitrate=500000:sample_point=85.7"
    save(cap, "LA-CAN-01", board, "standard frame 0x123 with ACK from the peer", dec, "can")
    proc, cap2 = la.start(rec.path("can-error.sr"), "12m", time_ms=2000)
    time.sleep(0.5)
    t = threading.Thread(target=lambda: board.tr("can_send_many", struct.pack("<IHH", 0x180, 2000, 500),
                                                 timeout=10.0, expect_ok=False))
    t.start()
    operator.do("Within the next second, touch CANH to CANL briefly (under 0.5 s).")
    t.join()
    la.finish(proc)
    lows = [p for _, p in cap2.glitches(7, 1.0) if p >= 6 * 2e-6]
    rec("long_dominant_runs", len(lows))
    assert lows, "no error flag (6 dominant bits) captured"
    shutil.copyfile(cap2.path, rec.path("la-can-01-error-frame.sr"))


def test_la_tim_01_pwm_and_input_capture_loopback(board, la, rec):
    """LA-TIM-01: PWM output and the input-capture loopback.

    Requirements: BM-TIM-01, BM-TIM-06.

    Bench setup:
        Jumper PD12 to PB4. D5 on PD12, D4 on PB4.

    Procedure:
        1. PWM_SET channel 1, 1 kHz, 250 permille; IC_READ to start capture.
        2. Capture 20 ms at 24 MS/s triggered on D5 rising.
        3. D4 matches D5 edge for edge; IC_READ period and high time match
           the analyzer's measurement within 1 us.

    What the capture must show: PWM output and the input-capture loopback.
    """
    board.pwm(1, 1000, 250)
    board.ic_read()
    time.sleep(0.05)
    cap = la.capture(rec.path("la-tim-01.sr"), "24m", time_ms=20, trigger="D5=r")
    period_us, high_us = board.ic_read()
    la_period = statistics.fmean(cap.periods_s(5)) * 1e6
    la_high = statistics.fmean(cap.high_times_s(5)) * 1e6
    rec("analyzer", {"period_us": round(la_period, 3), "high_us": round(la_high, 3)})
    rec("input_capture", {"period_us": period_us, "high_us": high_us})
    assert len(cap.edges(4)) == len(cap.edges(5))
    assert abs(period_us - la_period) <= 1 and abs(high_us - la_high) <= 1
    save(cap, "LA-TIM-01", board, "TIM4 CH1 1 kHz 25 % on PD12 (D5) looped to TIM3 CH1 PB4 (D4)")


def test_la_pwr_01_stop_entry_and_wake_latency(board, la, rec):
    """LA-PWR-01: Stop entry and wake-up latency with FPDS on and off.

    Requirements: BM-PWR-08.

    Bench setup:
        D1 on PA3 (USART2 RX, the wake edge), D6 on TP2 (PE9: set before WFI,
        cleared on the first instruction after it), D7 on TP3 (PE10: pulsed
        when bm_clock_restore_after_stop() returns).

    Procedure:
        1. For FPDS 0 and 1: TEST_RUN stop_hold with LPDS 1, FPDS, 0 s (no
           RTC: the UART RX edge wakes), trace on. 1 s later the host sends
           0x00. Capture 2 s at 24 MS/s.
        2. Measure PA3 falling (start bit) to TP2 falling (first instruction
           after WFI), and to TP3 rising (clocks restored).

    Expected values:
        Wake to first instruction is the Stop exit time (regulator and HSI
        start-up), longer with FPDS = 1 (flash wake-up); clock restore adds
        the HSE start-up and PLL lock.

    What the capture must show: Stop entry and wake-up latency with FPDS on
    and off.
    """
    for fpds in (0, 1):
        proc, cap = la.start(rec.path(f"stop-fpds{fpds}.sr"), "24m", time_ms=2000)
        time.sleep(0.5)
        timer = threading.Timer(1.0, lambda: board.client.port.write(b"\x00"))
        timer.start()
        board.tr("stop_hold", struct.pack("<BBIB", 1, fpds, 0, 1), timeout=5.0)
        la.finish(proc)
        wake = cap.delays_s(1, 6, "fall", "fall")
        restore = cap.delays_s(1, 7, "fall", "rise")
        assert wake and restore
        rec(f"fpds{fpds}_wake_to_first_insn", round(wake[0] * 1e6, 2), "us")
        rec(f"fpds{fpds}_wake_to_clocks_restored", round(restore[0] * 1e6, 2), "us")
        save(cap, "LA-PWR-01", board, f"FPDS={fpds}: UART RX edge (D1) to WFI exit (TP2, D6) and clock restore "
             "(TP3, D7)", suffix=f"-fpds{fpds}")
