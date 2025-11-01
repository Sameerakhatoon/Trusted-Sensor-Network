# SPDX-License-Identifier: Apache-2.0
"""Milestone M6 hardware tests: timers, ADC, flash, hardware CRC.

Spec 7.4 and 8a M6 Mh: HIL-TIM-01 to HIL-TIM-03, HIL-ADC-01, HIL-ADC-02,
HIL-FLASH-01, HIL-FLASH-02, HIL-CRC-01.
"""
import struct
import threading
import time

import pytest

from benchlib import DS, framing, pct

pytestmark = [pytest.mark.hil]


@pytest.mark.la
@pytest.mark.parametrize("freq_hz,rate,ms", [(1, "1m", 3500), (1000, "24m", 200), (20_000, "24m", 100),
                                             (100_000, "24m", 50)])
def test_hil_tim_01_pwm_frequency_and_duty(board, la, rec, freq_hz, rate, ms):
    """HIL-TIM-01: PWM frequency and duty at 1 Hz, 1 kHz, 20 kHz, 100 kHz.

    Requirements: BM-TIM-02.

    Bench setup:
        Analyzer D5 on PD12 (TIM4 CH1). The self-test jumper PD12 to PB4 may
        stay fitted.

    Procedure:
        1. PWM_SET channel 1 at the frequency, 250 permille duty
           (bm_pwm_set computes PSC and ARR from the 84 MHz timer clock).
        2. Capture (1 MS/s for 3.5 s at 1 Hz; 24 MS/s otherwise) and compute
           the mean frequency (first to last rising edge) and mean duty.

    Expected values:
        Frequency exact to the analyzer's resolution; duty 25.0 percent. At
        100 kHz one sample (41.7 ns) is 0.4 percent of the period, so the
        duty is the mean over about 5,000 periods (the analyzer and the
        board clocks are not related, so the sampling error averages out).

    Pass criterion (spec 7.4): error under 0.1 percent (frequency relative;
    duty as a fraction of the period).
    """
    board.pwm(1, freq_hz, 250)
    time.sleep(0.05 + 2.0 / freq_hz)
    cap = la.capture(rec.path(f"pwm-{freq_hz}hz.sr"), rate, time_ms=ms)
    f = cap.frequency(5)
    duty = cap.duty(5)
    rec(f"freq_{freq_hz}", round(f, 6), "Hz", error_pct=round(pct(f, freq_hz), 5))
    rec(f"duty_{freq_hz}", round(duty * 100, 4), "%")
    assert abs(pct(f, freq_hz)) < 0.1
    assert abs(duty - 0.25) < 0.001


def test_hil_tim_02_input_capture_loopback(board, rec):
    """HIL-TIM-02: PD12 to PB4 loopback; input capture measures the PWM.

    Requirements: BM-TIM-03, BM-TIM-04, BM-TIM-06.

    Bench setup:
        Self-test jumper from PD12 (TIM4 CH1) to PB4 (TIM3 CH1, NJTRST,
        free under SWD).

    Procedure:
        1. PWM_SET channel 1 at 1 kHz, 250 permille.
        2. IC_READ (starts PWM input mode on TIM3 at 1 MHz), wait 100 ms,
           IC_READ 10 times; take the last values.
        3. PWM_SET 10 Hz (100 ms period, beyond the 65.5 ms window of a
           16-bit counter at 1 MHz); wait 500 ms; TEST_RUN ic_status: last
           result code and overcapture count.

    Expected values:
        Period 1000 us, high time 250 us. At 10 Hz the result code is
        BM_ERR_RANGE.

    Pass criterion (spec 7.4): period within 0.1 percent, high time within
    1 us.
    """
    board.pwm(1, 1000, 250)
    board.ic_read()
    time.sleep(0.1)
    for _ in range(10):
        period, high = board.ic_read()
        time.sleep(0.01)
    rec("period", period, "us")
    rec("high", high, "us")
    assert abs(pct(period, 1000)) <= 0.1
    assert abs(high - 250) <= 1
    board.pwm(1, 10, 250)
    time.sleep(0.5)
    _st, body = board.tr("ic_status")
    code, overcaptures = struct.unpack("<bI", body[:5])
    rec("slow_signal_code", code, overcaptures=overcaptures)
    assert code == -13, "10 Hz input not reported as BM_ERR_RANGE"
    board.pwm(1, 1000, 250)


def test_hil_tim_03_lsi_through_tim5(board, rec):
    """HIL-TIM-03: LSI measured through TIM5 CH4.

    Requirements: BM-TIM-05.

    Bench setup:
        Board only. Note the ambient temperature (the LSI drifts with it).

    Procedure:
        1. TEST_RUN lsi five times (LSI routed internally to TIM5 CH4 through
           TIM5_OR, periods captured against the 84 MHz timer clock).
        2. Record each value and the spread.

    Expected values:
        Near 32 kHz typical; DS8626 range 17 to 47 kHz; repeat readings
        agree within 0.5 percent.

    Pass criterion (spec 7.4): value recorded and inside the DS8626 LSI
    range.
    """
    vals = []
    for _ in range(5):
        _st, b = board.tr("lsi", timeout=2.0)
        vals.append(struct.unpack("<I", b[:4])[0])
    rec("lsi_hz", vals[-1], "Hz", all=vals)
    assert all(DS["lsi_min_hz"] <= v <= DS["lsi_max_hz"] for v in vals)
    assert (max(vals) - min(vals)) / min(vals) <= 0.005


def _adc_mean(board, n=10):
    vals = []
    last = None
    for _ in range(n):
        r = board.adc_read()
        if last is not None:
            assert r["seq"] != last, "ADC scan sequence did not advance"
        last = r["seq"]
        vals.append(r)
        time.sleep(0.02)
    return {k: sum(v[k] for v in vals) / n for k in ("ext_mv", "vdda_mv", "temp_c")}


@pytest.mark.power
def test_hil_adc_01_potentiometer_sweep(board, operator, meter, rec):
    """HIL-ADC-01: potentiometer sweep from 0 to 3 V on PA1.

    Requirements: BM-ADC-02, BM-ADC-03.

    Bench setup:
        10 kohm trimmer: ends to 3V and GND, wiper to PA1 (ADC123_IN1).
        Multimeter (DC volts) between PA1 and GND.

    Procedure:
        1. For seven wiper positions from fully GND to fully 3V, roughly
           0, 0.5, 1.0, 1.5, 2.0, 2.5 V and the top: set the wiper, read the
           meter, ADC_READ ten times (100 Hz TIM8-triggered scan, DMA2
           stream 4) and average ext_mv.
        2. Check the scan sequence number advances between reads.

    Expected values:
        ext_mv rising with every position; equal to the meter within
        2 percent (with a 20 mV floor at the bottom of the sweep, where the
        ADC offset and the meter's last digit dominate).

    Pass criterion (spec 7.4): monotonic, within 2 percent of a multimeter
    reading.
    """
    prev = -1.0
    for i, target in enumerate(("0 V (fully to GND)", "about 0.5 V", "about 1.0 V", "about 1.5 V", "about 2.0 V",
                                "about 2.5 V", "the top (fully to 3V)")):
        operator.do(f"Set the potentiometer to {target}.")
        v_meter = meter.read(f"pa1_{i}", "mV", "Meter on PA1 to GND, DC volts", meter_range="V 20",
                             method="DMM across PA1-GND")
        adc = _adc_mean(board)["ext_mv"]
        rec(f"adc_{i}", round(adc, 1), "mV", meter_mv=v_meter)
        assert adc > prev, "sweep not monotonic"
        prev = adc
        assert abs(adc - v_meter) <= max(0.02 * v_meter, 20.0)


@pytest.mark.power
def test_hil_adc_02_vdda_and_temperature_after_warmup(board, meter, ambient, rec):
    """HIL-ADC-02: VDDA and die temperature after a 10 minute warm-up.

    Requirements: BM-ADC-04, BM-ADC-05.

    Bench setup:
        Board powered for at least 10 minutes at 168 MHz running test_agent.
        Multimeter (DC volts) on the board's 3V pin to GND (VDDA is tied to
        VDD on the Discovery board). Ambient thermometer near the board.

    Procedure:
        1. Wait until the board has been up for 10 minutes (GET_INFO uptime).
        2. ADC_READ ten times; average vdda_mv and temp_c (VDDA from
           VREFINT_CAL at 0x1FFF7A2A; temperature from TS_CAL1 0x1FFF7A2C and
           TS_CAL2 0x1FFF7A2E, scaled by VDDA / 3.3 V).
        3. Meter reading of the 3V pin; ambient temperature.

    Expected values:
        VDDA about 2.9 to 3.0 V on the Discovery (its regulator output minus
        a diode drop); die temperature a few degrees above ambient
        (self-heating at 168 MHz).

    Pass criterion (spec 7.4): VDDA within 2 percent of the meter on the 3V
    pin; temperature plausible (offset to ambient recorded; accepted from
    -5 to +20 degC).
    """
    up = board.info()["uptime_ms"] / 1000.0
    if up < 600:
        time.sleep(600 - up)
    a = _adc_mean(board)
    v_meter = meter.read("vdd_3v_pin", "mV", "Meter on the 3V pin to GND, DC volts", meter_range="V 20",
                         method="DMM across 3V-GND")
    rec("vdda", round(a["vdda_mv"], 1), "mV", meter_mv=v_meter)
    rec("die_temp", round(a["temp_c"], 1), "degC", ambient_c=ambient,
        offset_c=round(a["temp_c"] - ambient, 1))
    assert abs(pct(a["vdda_mv"], v_meter)) <= 2.0
    assert -5.0 <= a["temp_c"] - ambient <= 20.0


def _pattern_crc(nwords):
    data = b"".join(struct.pack(">I", 0xA5000000 | i) for i in range(nwords))
    return framing.crc32_mpeg2(data)


def test_hil_flash_01_sector11_erase_program_verify_times(board, rec):
    """HIL-FLASH-01: erase sector 11, program 128 KB, verify, measure times.

    Requirements: BM-FLASH-03, BM-FLASH-04, BM-FLASH-08, BM-FLASH-09.

    Bench setup:
        Board only, USB power (2.7 to 3.6 V, PSIZE x32).

    Procedure:
        1. FLASH_TEST op 1: erase sector 11 (128 KB); reply erase time in us
           measured by the firmware.
        2. FLASH_TEST op 4: sector reads all 0xFF (bm_flash_is_erased).
        3. FLASH_TEST op 2 with 32,768 words: program 0xA5000000 | i word by
           word; the driver reads every word back (CPU verify). The host
           times the request.
        4. FLASH_TEST op 3 with 32,768 words: hardware CRC over the sector.
           Compare with CRC-32/MPEG-2 of the same words computed on the host
           (each word fed most significant byte first, as CRC_DR does). A
           stale ART data cache after programming would show here as the
           CRC of an erased sector (BM-FLASH-08).
        5. Erase again to leave the sector clean.

    Expected values (DS8626, docs/hw/ds8626-values.md):
        Erase 128 KB: 1 s typical, 2 s maximum. Word program: 16 us typical,
        100 us maximum (the host-timed figure is an upper bound: it includes
        the read-back and the UART round trip).

    Pass criterion (spec 7.4): contents correct; times recorded and inside
    DS8626 maximums.
    """
    st, b = board.flash_test(1, timeout=10.0)
    assert st == 0
    erase_us = struct.unpack("<I", b[:4])[0]
    rec("erase_128k", erase_us / 1e6, "s")
    assert erase_us / 1e6 <= DS["erase_128k_max_s"]
    st, b = board.flash_test(4)
    assert st == 0 and b[0] == 1
    t0 = time.monotonic()
    st, b = board.flash_test(2, 32768, timeout=30.0)
    dt = time.monotonic() - t0
    assert st == 0 and struct.unpack("<I", b[:4])[0] == 32768
    per_word_us = dt / 32768 * 1e6
    rec("program_128k", round(dt, 3), "s", per_word_us_upper_bound=round(per_word_us, 2))
    assert per_word_us <= DS["word_program_max_us"]
    st, b = board.flash_test(3, 32768, timeout=10.0)
    crc = struct.unpack("<I", b[:4])[0]
    rec("crc_hw", f"0x{crc:08x}", host=f"0x{_pattern_crc(32768):08x}")
    assert st == 0 and crc == _pattern_crc(32768)
    st, _ = board.flash_test(1, timeout=10.0)
    assert st == 0


@pytest.mark.can2
def test_hil_flash_02_erase_with_iwdg_and_can_traffic(board, can_peer, operator, rec):
    """HIL-FLASH-02: erase with the IWDG at 500 ms and CAN traffic arriving.

    Requirements: BM-FLASH-07.

    Bench setup:
        Two nodes on the CAN bus (see test_m5_can.py). The IWDG cannot be
        stopped once started, so the board is power-cycled at the end.

    Procedure:
        1. TEST_RUN iwdg 500 ms (checkpoints keep checking in, so only a
           stall longer than 500 ms resets).
        2. The peer starts TEST_RUN can_send_many: 3,000 frames, ID 0x181,
           one every 1000 us.
        3. 0.5 s later, FLASH_TEST op 1 (erase sector 11, 1 to 2 s). The
           busy-wait runs from .ramfunc and refreshes the IWDG; interrupts
           whose handlers live in flash are masked meanwhile.
        4. After the peer finishes: GET_INFO (no reset: same boot count,
           uptime continues) and STATS can on the node.

    Expected values:
        No IWDG reset. CAN frames that arrive during the erase pile up in
        the 3-deep hardware FIFO; the rest are lost (FOVR counts them) or
        delayed. Expected loss is about (erase time / 1 ms) - 3 frames;
        record the actual numbers.

    Pass criterion (spec 7.4): no watchdog reset; CAN frames during the
    erase show the expected loss or delay, recorded.
    """
    boot0 = board.info()["boot_count"]
    c0 = board.stats_named()["can"]
    board.tr("iwdg", struct.pack("<I", 500))
    out = {}

    def peer_send():
        _st, b = can_peer.tr("can_send_many", struct.pack("<IHH", 0x181, 3000, 1000), timeout=20.0)
        out["sent"] = struct.unpack("<I", b[:4])[0]

    t = threading.Thread(target=peer_send)
    t.start()
    time.sleep(0.5)
    st, b = board.flash_test(1, timeout=10.0)
    erase_s = struct.unpack("<I", b[:4])[0] / 1e6
    t.join()
    time.sleep(0.2)
    info = board.info()
    c1 = board.stats_named()["can"]
    received = c1["rx_fifo0"] - c0["rx_fifo0"]
    lost = out["sent"] - received
    rec("erase", round(erase_s, 3), "s")
    rec("frames_sent", out["sent"])
    rec("frames_received", received)
    rec("frames_lost", lost, expected_about=max(0, int(erase_s * 1000) - 3))
    rec("fovr", c1["fifo_overruns"] - c0["fifo_overruns"])
    assert st == 0
    assert info["boot_count"] == boot0, "the board reset during the erase"
    assert info["reset_cause"] != "IWDG"
    operator.power_cycle("stop the IWDG started by this test")


def test_hil_crc_01_check_value_and_busy_from_isr(board, rec):
    """HIL-CRC-01: hardware CRC check value; concurrent use refused.

    Requirements: BM-CRC-01, BM-CRC-03.

    Bench setup:
        Board only.

    Procedure:
        1. TEST_RUN crc_hw: the CRC unit over "123456789" (padded and fed as
           CRC-32/MPEG-2 defines). Compare with the host implementation.
        2. TEST_RUN crc_busy: main takes the CRC lock and starts a long
           computation; a timer ISR tries bm_crc_hw() meanwhile. Reply: the
           ISR's status and main's result over the same "123456789".

    Expected values:
        0x0376E6E7 from the device and from the host. ISR status BM_ERR_BUSY
        (-2); main's result still 0x0376E6E7 (not corrupted by the ISR).

    Pass criterion (spec 7.4): 0x0376E6E7; BUSY returned.
    """
    _st, b = board.tr("crc_hw")
    crc = struct.unpack("<I", b[:4])[0]
    rec("crc_hw", f"0x{crc:08x}")
    assert crc == 0x0376E6E7 == framing.crc32_mpeg2(b"123456789")
    _st, b = board.tr("crc_busy")
    isr_status, main_crc = struct.unpack("<bI", b[:5])
    rec("isr_status", isr_status, main_crc=f"0x{main_crc:08x}")
    assert isr_status == -2
    assert main_crc == 0x0376E6E7
