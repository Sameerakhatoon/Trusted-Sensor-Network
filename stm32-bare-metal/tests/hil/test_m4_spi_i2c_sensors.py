# SPDX-License-Identifier: Apache-2.0
"""Milestone M4 hardware tests: SPI accelerometer, I2C, BME280.

Spec 7.4 and 8a M4 Mh: HIL-SPI-01, HIL-ACC-01, HIL-ACC-02, HIL-I2C-01,
HIL-I2C-02, HIL-BME-01, HIL-BME-02.
"""
import math
import re
import struct
import time

import pytest

import benchlib

pytestmark = [pytest.mark.hil]

WHO_AM_I = {0x3F: "LIS3DSH", 0x3B: "LIS302DL"}
# A read/write register with no side effect on the data path, per part:
# LIS3DSH OFF_X (0x10), LIS302DL FF_WU_THS_1 (0x32).
RW_REG = {0x3F: 0x10, 0x3B: 0x32}
BME_ADDR = 0x76
CS43L22_ADDR = 0x4A


@pytest.mark.parametrize("prescaler", [
    16,
    pytest.param(64, marks=pytest.mark.image("spi_slow")),
])
def test_hil_spi_01_whoami_and_register_rw_polled_and_dma(board, rec, prescaler):
    """HIL-SPI-01: WHO_AM_I and register read/write, polled and DMA, /16 and /64.

    Requirements: BM-SPI-03.

    Bench setup:
        Board only: SPI1 on PA5/PA6/PA7 with CS on PE3 is wired to the
        on-board accelerometer. The /64 case uses an image built with
        BM_SPI_SLOW=ON (BM_ELF_SPI_SLOW).

    Procedure:
        1. TEST_RUN spi_whoami (polled, 2 bytes): ID and SPI1 CR1; check the
           CR1 BR field matches the prescaler (/16 = 0b011, /64 = 0b101).
        2. Polled write of 0x5A to the part's spare read/write register
           (LIS3DSH OFF_X 0x10, LIS302DL FF_WU_THS_1 0x32), polled read back.
        3. DMA read of the same register (a 16-byte transfer, above the
           8-byte polled limit, so bm_spi_xfer uses DMA2 streams 2 and 3):
           byte 1 holds the value. STATS spi dma_transfers increases by 1.
        4. DMA read starting at WHO_AM_I: byte 1 is the ID.
        5. Restore the register to 0.

    Expected values:
        ID 0x3F (LIS3DSH) or 0x3B (LIS302DL); read back 0x5A on both paths.

    Pass criterion (spec 7.4): correct values.
    """
    _st, body = board.tr("spi_whoami")
    who, acc_type = body[0], body[1]
    cr1 = struct.unpack("<I", body[2:6])[0]
    br = (cr1 >> 3) & 7
    rec("who_am_i", f"0x{who:02x}", cr1=f"0x{cr1:04x}")
    assert who in WHO_AM_I, f"unknown accelerometer ID 0x{who:02x}"
    assert br == {16: 0b011, 64: 0b101}[prescaler], f"SPI1 BR field {br:03b} for /{prescaler}"
    reg = RW_REG[who]
    board.spi([reg, 0x5A])
    _st, rx = board.spi([0x80 | reg, 0])
    assert rx[1] == 0x5A, "polled read back failed"
    d0 = board.stats_named()["spi"]["dma_transfers"]
    _st, rx = board.spi([0x80 | reg] + [0] * 15)
    assert rx[1] == 0x5A, "DMA read back failed"
    _st, rx = board.spi([0x8F] + [0] * 15)
    assert rx[1] == who
    d1 = board.stats_named()["spi"]["dma_transfers"]
    rec("dma_transfers_added", d1 - d0)
    assert d1 - d0 >= 2, "the 16-byte transfers did not use DMA"
    board.spi([reg, 0x00])


def _recorded_who_am_i():
    path = benchlib.ROOT / "docs" / "hw" / "board-revision.md"
    for line in path.read_text().splitlines():
        if "WHO_AM_I" in line and "HIL-ACC-01" in line:
            m = re.search(r"0x([0-9a-fA-F]{2})", line.split("|")[2])
            return int(m.group(1), 16) if m else None
    return None


def test_hil_acc_01_detected_part_matches_board_revision(board, operator, rec):
    """HIL-ACC-01: accelerometer type detected and matching the board record.

    Requirements: BM-ACC-01.

    Bench setup:
        Board only. docs/hw/board-revision.md filled in from the silkscreen
        (MB997 revision letter and package marking, milestone M0).

    Procedure:
        1. GET_INFO accelerometer field and TEST_RUN spi_whoami.
        2. Read the WHO_AM_I recorded in docs/hw/board-revision.md (row
           "WHO_AM_I read at boot (HIL-ACC-01)"). If it still says pending,
           ask the operator for the revision letter and record the value
           read, so the document can be completed from this log.
        3. Compare.

    Expected values:
        MB997C, D, E: LIS3DSH, 0x3F. MB997B: LIS302DL, 0x3B. MB997G:
        IIS2DLPC, reported as unknown (needs a third backend).

    Pass criterion (spec 7.4): detected ID matches docs/hw/board-revision.md.
    """
    info = board.info()
    _st, body = board.tr("spi_whoami")
    who = body[0]
    rec("accelerometer", info["accelerometer"], who_am_i=f"0x{who:02x}")
    recorded = _recorded_who_am_i()
    if recorded is None:
        letter = operator.ask("MB997 revision letter on the silkscreen (B, C, D, E, G)")
        rec("silkscreen_revision", letter)
        rec("board_revision_md", "pending: copy the values above into docs/hw/board-revision.md")
        assert info["accelerometer"] == WHO_AM_I.get(who, "unknown")
        return
    assert who == recorded, f"read 0x{who:02x}, board-revision.md says 0x{recorded:02x}"
    assert info["accelerometer"] == WHO_AM_I.get(who, "unknown")


def test_hil_acc_02_drdy_sampling_and_gravity(board, operator, rec):
    """HIL-ACC-02: 100 Hz data-ready sampling for 60 s; gravity magnitude.

    Requirements: BM-ACC-03, BM-ACC-04, BM-ACC-05.

    Bench setup:
        Board flat and still on the bench (no vibration from the analyzer
        cable or the meter leads).

    Procedure:
        1. TEST_RUN acc_sample: sample counter and the last sample in mg.
        2. Wait 60 s (host clock), TEST_RUN acc_sample again.
        3. During the wait, read 20 samples at 2 s intervals and compute the
           magnitude sqrt(x^2 + y^2 + z^2) of each.
        4. STATS spi: acc_drdy_stalls unchanged.

    Expected values:
        About 6000 new samples (100 Hz output data rate; the LIS3DSH ODR
        tolerance is in its datasheet). Magnitude about 1000 mg, mostly on Z.

    Pass criterion (spec 7.4): 6000 samples plus or minus 1 percent;
    magnitude 1000 mg plus or minus 10 percent at rest.
    """
    operator.do("Place the board flat and still; do not touch it for 60 s.")
    _st, b0 = board.tr("acc_sample")
    n0 = struct.unpack("<I", b0[:4])[0]
    stalls0 = board.stats_named()["spi"]["acc_drdy_stalls"]
    t0 = time.monotonic()
    mags = []
    while time.monotonic() - t0 < 60.0:
        time.sleep(2.0)
        _st, b = board.tr("acc_sample")
        x, y, z = struct.unpack("<hhh", b[4:10])
        mags.append(math.sqrt(x * x + y * y + z * z))
    _st, b1 = board.tr("acc_sample")
    dt = time.monotonic() - t0
    n = struct.unpack("<I", b1[:4])[0] - n0
    expected = 100.0 * dt
    mean_mag = sum(mags) / len(mags)
    rec("samples", n, expected=round(expected))
    rec("magnitude_mean", round(mean_mag, 1), "mg", min=round(min(mags)), max=round(max(mags)))
    rec("drdy_stalls", board.stats_named()["spi"]["acc_drdy_stalls"] - stalls0)
    assert abs(n - expected) <= 0.01 * expected
    assert all(900.0 <= m <= 1100.0 for m in mags)


def _acc_fifo(board, watermark, run_ms, hold_ms=0):
    # Arguments after the TEST_RUN id: watermark (1), run ms (2), hold-off ms (2,
    # optional); reply layout in apps/test_agent/periph_cmds.c acc_fifo_run.
    args = struct.pack("<BH", watermark, run_ms)
    if hold_ms:
        args += struct.pack("<H", hold_ms)
    st, r = board.tr("acc_fifo", args, timeout=run_ms / 1000.0 + 10.0)
    calls, samples = struct.unpack_from("<II", r, 0)
    nmin, nmax = r[8], r[9]
    ovrn, ms, stalls = struct.unpack_from("<III", r, 10)
    x, y, z = struct.unpack_from("<hhh", r, 22)
    return {"st": st, "calls": calls, "samples": samples, "nmin": nmin, "nmax": nmax, "ovrn": ovrn, "ms": ms,
            "stalls": stalls, "x": x, "y": y, "z": z}


def test_hil_acc_02_fifo_watermark_400hz(board, operator, rec):
    """HIL-ACC-02 FIFO step: 400 Hz output through the FIFO watermark.

    Requirements: BM-ACC-07.

    Bench setup:
        Board flat and still on the bench, as for the data-ready step.

    Procedure:
        1. TEST_RUN acc_fifo, watermark 25, 10 s: init(400, 2) and
           enable_fifo(25); every watermark interrupt reads FIFO_SRC and one
           DMA burst of 25 x 6 bytes.
        2. TEST_RUN acc_fifo, watermark 25, 1 s, with EXTI 0 held off for
           200 ms: the FIFO is not serviced.
        3. TEST_RUN acc_fifo, watermark 25, 1 s, held off for 70 ms.

    Expected values (LIS3DSH datasheet: ODR 400 Hz with CTRL_REG4 ODR =
    0111; FIFO of 32 samples of X, Y, Z; FIFO_SRC bit 7 WTM, bit 6 OVRN;
    sensitivity 0.06 mg/digit at +/-2 g; the datasheet gives the ODR as a
    nominal value, so the measured rate is recorded and checked to 5
    percent):
        1. At least 25 samples per callback (each burst drains the fill
           level, FSS, so 26 when a sample lands during the FIFO_SRC read), about 4000 samples in
           10 s, no overrun, no INT1 stall, magnitude of the last sample
           about 1000 mg.
        2. 200 ms at 400 Hz is 80 samples against a 32-sample FIFO: at least
           one callback reports overrun, n stays 25, callbacks continue.
        3. 70 ms is 28 samples: more than the watermark, fewer than 32.
           With the FIFO 32 deep (the model's assumption, difference 33) no
           overrun is reported; if CTRL_REG6 WTM_EN limits the depth to the
           watermark, it is. The result is recorded to settle that question
           for the driver and the model; it does not fail the test.

    Pass criterion: steps 1 and 2 as above.
    """
    operator.do("Place the board flat and still; do not touch it for 15 s.")
    r = _acc_fifo(board, 25, 10000)
    rate = r["samples"] * 1000.0 / r["ms"] if r["ms"] else 0.0
    mag = math.sqrt(r["x"] ** 2 + r["y"] ** 2 + r["z"] ** 2)
    rec("fifo_run", r, rate_hz=round(rate, 1), magnitude_mg=round(mag))
    assert r["st"] == 0
    # Since v0.9.6 each burst drains the whole fill level (FSS), so a sample that
    # lands between the INT1 edge and the FIFO_SRC read makes a burst of 26.
    assert r["samples"] >= r["calls"] * 25 and r["nmin"] >= 25 and r["nmax"] <= 26
    assert abs(rate - 400.0) <= 0.05 * 400.0
    assert r["ovrn"] == 0 and r["stalls"] == 0
    assert 900.0 <= mag <= 1100.0
    o = _acc_fifo(board, 25, 1000, 200)
    rec("fifo_overrun_200ms", o)
    assert o["ovrn"] >= 1 and o["nmin"] >= 25 and o["nmax"] <= 31 and o["calls"] >= 5
    d = _acc_fifo(board, 25, 1000, 70)
    rec("fifo_depth_probe_70ms", d, depth_limited_to_watermark=d["ovrn"] >= 1)


def _i2c_ids(board):
    _st, bme = board.i2c(BME_ADDR, [0xD0], 1)
    _st, cs = board.i2c(CS43L22_ADDR, [0x01], 1)
    return bme[0], cs[0]


def test_hil_i2c_01_bme280_and_cs43l22_at_400_and_88_khz(board, rec):
    """HIL-I2C-01: BME280 and CS43L22 both answer on the shared bus.

    Requirements: BM-I2C-03.

    Bench setup:
        BME280 module on PB6 (SCL) and PB9 (SDA), SDO to GND (address 0x76),
        CSB to 3V, VIN to 3V. The CS43L22 (0x4A) shares the bus; its reset
        is PD4, held low by the test agent until this test raises it.

    Procedure:
        1. GPIO_SET PD4 high (CS43L22 out of reset), wait 10 ms.
        2. At 400 kHz (the default): I2C_XFER write 0xD0, read 1 from 0x76;
           write 0x01, read 1 from 0x4A.
        3. TEST_RUN i2c_speed 1 (Standard mode at 88 kHz, CCR 239, TRISE 43;
           88 kHz because of the repeated-START setup-time erratum, BM-I2C-07);
           repeat step 2.
        4. TEST_RUN i2c_speed 0 (back to 400 kHz); PD4 low again.

    Expected values:
        BME280 chip ID 0x60 (0x58 would mean a BMP280 module). CS43L22 ID
        register 0x01: bits 7 to 3 are 11100, so (value & 0xF8) == 0xE0;
        bits 2 to 0 are the revision.

    Pass criterion (spec 7.4): correct IDs.
    """
    board.gpio_set("D", 4, 1)
    time.sleep(0.01)
    try:
        for speed, label in ((0, "400k"), (1, "88k")):
            if speed:
                board.tr("i2c_speed", bytes([speed]))
            bme, cs = _i2c_ids(board)
            rec(f"bme280_id_{label}", f"0x{bme:02x}")
            rec(f"cs43l22_id_{label}", f"0x{cs:02x}")
            assert bme == 0x60, "BME280 ID wrong (0x58 is a BMP280)"
            assert cs & 0xF8 == 0xE0
    finally:
        board.tr("i2c_speed", b"\x00", expect_ok=False)
        board.gpio_set("D", 4, 0)


def test_hil_i2c_02_100k_transfers_zero_errors(board, rec):
    """HIL-I2C-02: 100,000 transfers at 400 kHz with zero errors.

    Requirements: BM-I2C-11.

    Bench setup:
        As HIL-I2C-01 (BME280 on PB6/PB9). Measured pull-ups recorded in
        docs/hw/i2c-electrical.md.

    Procedure:
        1. STATS i2c block (transfers, NACKs, timeouts, BERR, ARLO, SWRST
           recoveries, bus clears, RCC resets, give-ups).
        2. TEST_RUN i2c_soak with 100,000: burst reads of 0xF7..0xFE from the
           BME280 back to back on the device (a host round trip per transfer
           would take far longer). Reply: transfers done, transfers failed.
        3. STATS i2c block again; compute the deltas.

    Expected values:
        100,000 done, 0 failed; transfers counter +100,000; NACK, timeout,
        ARLO, recovery and give-up deltas 0. BERR may be non-zero (the F4
        spurious master-mode BERR is cleared and counted, BM-I2C-06); record
        it.

    Pass criterion (spec 7.4): zero errors; counters exported.
    """
    s0 = board.stats_named()["i2c"]
    _st, body = board.tr("i2c_soak", struct.pack("<IB", 100_000, BME_ADDR), timeout=120.0)
    done, failed = struct.unpack("<II", body[:8])
    s1 = board.stats_named()["i2c"]
    delta = {k: s1[k] - s0[k] for k in s0}
    rec("done", done)
    rec("failed", failed)
    rec("counter_deltas", delta)
    assert done == 100_000 and failed == 0
    assert delta["transfers"] >= 100_000
    for k in ("nacks", "timeouts", "arlo", "swrst_recoveries", "bus_clears", "rcc_resets", "give_ups"):
        assert delta[k] == 0, f"{k} +{delta[k]}"


def _station_pressure_hpa(sea_level_hpa, altitude_m):
    # International barometric formula, as weather services use it to reduce
    # station pressure to sea level; inverted here.
    return sea_level_hpa * (1.0 - 2.25577e-5 * altitude_m) ** 5.25588


def test_hil_bme_01_readings_against_reference(board, operator, rec):
    """HIL-BME-01: BME280 readings against a room reference.

    Requirements: BM-BME-05.

    Bench setup:
        BME280 module on flying leads at least 10 cm from the board (the
        F407 and the regulator warm the air around them). A reference
        thermometer next to the module; the current sea-level pressure (QNH)
        from the nearest weather station and the bench altitude; a reference
        hygrometer if available. Let everything settle for 15 minutes.

    Procedure:
        1. I2C read of the chip ID: 0x60.
        2. TEST_RUN bme_measure 5 times, 2 s apart (forced mode, oversampling
           x1, measurement wait from the datasheet formula). Average.
        3. Enter the reference temperature, QNH and altitude, and the
           reference humidity (or leave it empty).
        4. Station pressure = QNH x (1 - 2.25577e-5 x h)^5.25588.

    Expected values (BME280 datasheet absolute accuracy, 0 to 65 degC):
        temperature within 1.0 degC; pressure within 1.0 hPa; humidity within
        3 %RH. The reference's own uncertainty adds to these; record it.

    Pass criterion (spec 7.4): within the BME280 datasheet absolute accuracy
    figures.
    """
    _st, cid = board.i2c(BME_ADDR, [0xD0], 1)
    assert cid[0] == 0x60
    temps, press, hums = [], [], []
    for _ in range(5):
        _st, b = board.tr("bme_measure", timeout=1.0)
        t100, p_q24_8, h_q22_10 = struct.unpack("<iII", b[:12])
        temps.append(t100 / 100.0)
        press.append(p_q24_8 / 256.0 / 100.0)
        hums.append(h_q22_10 / 1024.0)
        time.sleep(2.0)
    t, p, h = (sum(v) / len(v) for v in (temps, press, hums))
    ref_t = float(operator.ask("Reference thermometer reading, degC"))
    qnh = float(operator.ask("Weather station sea-level pressure (QNH), hPa"))
    alt = float(benchlib.env("BM_ALTITUDE_M") or operator.ask("Bench altitude, m"))
    ref_h_txt = operator.ask("Reference humidity in %RH (empty if no hygrometer)")
    ref_p = _station_pressure_hpa(qnh, alt)
    rec("temperature", round(t, 2), "degC", reference=ref_t)
    rec("pressure", round(p, 2), "hPa", reference=round(ref_p, 2), qnh=qnh, altitude_m=alt)
    rec("humidity", round(h, 1), "%RH", reference=ref_h_txt or "none")
    assert abs(t - ref_t) <= 1.0
    assert abs(p - ref_p) <= 1.0
    if ref_h_txt:
        assert abs(h - float(ref_h_txt)) <= 3.0


def test_hil_bme_02_compensation_cycle_cost(board, rec):
    """HIL-BME-02: DWT cycle cost of each compensation function.

    Requirements: BM-BME-06.

    Bench setup:
        Board and BME280 as in HIL-BME-01. Debug image at 168 MHz with the
        flash ART accelerator on (the cycle counts depend on both).

    Procedure:
        1. TEST_RUN bme_cycles: the firmware takes one raw sample, then times
           each of the temperature (32-bit), pressure (64-bit) and humidity
           (32-bit) compensation functions with DWT CYCCNT, 100 calls each,
           and replies min and max cycles per function.
        2. Write the table to bme280-cycles.md in the test log folder; copy
           it into docs/perf/ after the run.

    Expected values:
        Hundreds of cycles for temperature and humidity, more for the 64-bit
        pressure path. Min and max close (no interrupts inside the timed
        region apart from the 1 ms tick).

    Pass criterion (spec 7.4): recorded in docs/perf/.
    """
    _st, b = board.tr("bme_cycles", timeout=2.0)
    vals = struct.unpack("<6I", b[:24])
    names = ("temperature", "pressure", "humidity")
    lines = ["| Function | Min cycles | Max cycles | Min us at 168 MHz |", "|---|---:|---:|---:|"]
    for i, n in enumerate(names):
        lo, hi = vals[2 * i], vals[2 * i + 1]
        rec(f"{n}_cycles", lo, max=hi)
        lines.append(f"| {n} | {lo} | {hi} | {lo / 168:.2f} |")
        assert 0 < lo <= hi
    rec.path("bme280-cycles.md").write_text(
        f"# BME280 compensation cost (HIL-BME-02)\n\nFirmware {board.info()['version']}.\n\n"
        + "\n".join(lines) + "\n")
