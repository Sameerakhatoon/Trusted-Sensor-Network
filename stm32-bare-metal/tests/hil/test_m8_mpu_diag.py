# SPDX-License-Identifier: Apache-2.0
"""Milestone M8 hardware tests: MPU, crash ring, asserts, SWO, FPU, GET_INFO.

Spec 7.4 and 8a M8 Mh: HIL-MPU-01, HIL-FLT-03, HIL-AST-01, HIL-LOG-03,
HIL-FPU-01, HIL-DIAG-01. This file sorts after the M1 to M7 files, so in a
full run HIL-MPU-01 also sees the crash check of every earlier test.
"""
import struct
import time

import pytest

import benchlib
from benchlib import FAULTS, case_block_lines, framing, protocol

pytestmark = [pytest.mark.hil]

FI_SRC = benchlib.ROOT / "apps" / "test_agent" / "fault_inject.c"


def _regions(board):
    _st, b = board.tr("mpu_regions")
    out = []
    for i in range(8):
        rbar, rasr = struct.unpack_from("<II", b, i * 8)
        if rasr & 1:
            out.append({"n": i, "base": rbar & ~0x1F, "size": 1 << (((rasr >> 1) & 0x1F) + 1),
                        "ap": (rasr >> 24) & 7, "xn": bool(rasr & (1 << 28))})
    return out


def test_hil_mpu_01_full_suite_with_mpu_no_memmanage(board, bench_state, rec):
    """HIL-MPU-01: MPU enabled, all drivers exercised, zero MemManage faults.

    Requirements: BM-MEM-05, BM-MPU-02.

    Bench setup:
        The full bench (as for the whole suite). Run the whole suite in one
        session (pytest tests/hil) so the per-test crash check has data; run
        alone, this test still exercises every driver once.

    Procedure:
        1. TEST_RUN mpu_regions: the MPU is enabled (status OK) and the
           region table holds: a no-access region at 0x00000000 (1 KB,
           NULL guard); SRAM1, SRAM2 and CCM execute-never; one executable
           read-only region (.ramfunc, 1 KB); the 256-byte no-access stack
           guard in the highest enabled region number.
        2. Exercise every driver once with the MPU on: SPI WHO_AM_I, I2C
           probe, BME280 measure, CAN self-test, ADC read, PWM and input
           capture, DMA m2m, CRC, flash erase of sector 11 (uses .ramfunc),
           RTC read, LSI measure, a short Stop.
        3. GET_INFO crash count unchanged.
        4. From the session: no test outside the fault-injection set left a
           new crash record (the board fixture checks after every test).

    Expected values:
        Region table as above; crash count unchanged; no unexpected record.

    Pass criterion (spec 7.4): zero MemManage faults during normal
    operation.
    """
    regs = _regions(board)
    rec("regions", [(r["n"], f"0x{r['base']:08x}", r["size"], r["ap"], r["xn"]) for r in regs])
    null = [r for r in regs if r["base"] == 0 and r["size"] == 1024]
    assert null and null[0]["ap"] == 0, "no NULL guard region"
    for base in (0x20000000, 0x2001C000, 0x10000000):
        cover = [r for r in regs if r["base"] <= base < r["base"] + r["size"]]
        assert cover and cover[-1]["xn"], f"0x{base:08x} is executable"
    exec_ram = [r for r in regs if 0x20000000 <= r["base"] < 0x20020000 and not r["xn"]]
    assert len(exec_ram) == 1 and exec_ram[0]["size"] == 1024 and exec_ram[0]["ap"] in (5, 6, 7)
    guard = [r for r in regs if r["size"] == 256 and r["ap"] == 0]
    assert guard and guard[0]["n"] == max(r["n"] for r in regs), "stack guard is not the highest region"

    c0 = board.info()["crash_count"]
    board.tr("spi_whoami")
    board.tr("i2c_probe", b"\x76")
    board.tr("bme_measure", expect_ok=False)
    board.tr("can_selftest", timeout=3.0)
    board.adc_read()
    board.pwm(1, 1000, 250)
    board.ic_read()
    board.tr("dma_m2m")
    board.tr("crc_hw")
    assert board.flash_test(1, timeout=10.0)[0] == 0
    board.tr("rtc")
    board.tr("lsi", timeout=2.0)
    board.lowpower(2, benchlib.WAKE_RTC, 1)
    assert board.info()["crash_count"] == c0
    rec("session_tests_checked", bench_state["tests_checked"])
    rec("session_unexpected_crashes", bench_state["unexpected_crashes"])
    assert not bench_state["unexpected_crashes"]


@pytest.mark.fi
def test_hil_flt_03_flash_ring_order_and_wrap(board, rec):
    """HIL-FLT-03: records copied to the flash ring; the wrap keeps the newest.

    Requirements: BM-FLT-08.

    Bench setup:
        Board only. About 3 minutes (one reboot per record).

    Procedure:
        1. CLEAR_CRASH (erases the ring).
        2. Inject udf, div_zero, unmapped_read in that order (each reboots;
           bm_diag_init copies the backup SRAM record into the next free ring
           slot and marks the backup copy consumed).
        3. GET_CRASH slots 0, 1, 2 (newest first): BUSFAULT, USAGEFAULT,
           USAGEFAULT, boot counts strictly decreasing; the backup copy
           (slot 0xFF) carries the CONSUMED flag.
        4. Inject udf 66 more times (69 records in all, past the 64-slot
           ring). The 65th record finds the ring full: bm_diag_init copies the
           newest 8 records to RAM, erases the ring sector from normal context
           (not from the fault handler), writes the 8 back and then stores the
           new record. Records 66 to 69 take the next free slots.
        5. Read slots 0 to 12 (newest first): all valid, boot counts strictly
           decreasing; slot 0 is the last injection; slot 13 is empty. The
           crash counter in GET_INFO went up by 69.

    Expected values:
        13 records (the 8 kept plus the 5 stored after the wrap), in order,
        none duplicated; the oldest 56 dropped; the board keeps booting.

    Pass criterion (spec 7.4): records retrievable in order; wrap handled.
    """
    board.clear_crash()
    c0 = board.info()["crash_count"]
    order = ["udf", "div_zero", "unmapped_read"]
    for k in order:
        m = board.mark()
        board.fault(k)
        board.wait_boot(m, timeout=5.0)
    got = [board.crash(i) for i in range(3)]
    assert [g["reason_name"] for g in got] == [FAULTS[k]["reason"] for k in reversed(order)]
    assert got[0]["boot_count"] > got[1]["boot_count"] > got[2]["boot_count"]
    backup = board.crash(0xFF)
    assert backup is None or "CONSUMED" in backup["flag_names"]
    for _ in range(66):
        m = board.mark()
        board.fault("udf")
        board.wait_boot(m, timeout=5.0)
    keep = 8
    expect = keep + (69 - 64)
    recs = [board.crash(i) for i in range(expect)]
    assert all(r and r["valid"] for r in recs)
    boots = [r["boot_count"] for r in recs]
    rec("ring_boot_counts", boots)
    assert all(a > b for a, b in zip(boots, boots[1:]))
    assert board.info()["crash_count"] - c0 == 69
    assert board.crash(expect) is None


@pytest.mark.fi
def test_hil_ast_01_assert_record_and_safe_mode(board, rec):
    """HIL-AST-01: assert record with PC, LR, line; three in 60 s = safe mode.

    Requirements: BM-AST-01, BM-AST-02.

    Bench setup:
        Board only, no debugger attached (power-cycled after flashing).

    Procedure:
        1. FAULT_INJECT assert_main; wait for the reboot; GET_CRASH slot 0.
        2. Check reason ASSERT, assert_pc and assert_lr non-zero, assert_line
           equal to the line of BM_ASSERT in the BM_FI_ASSERT_MAIN case of
           apps/test_agent/fault_inject.c (the record stores no file name).
        3. Two more assert_main injections within 60 s of the first.
        4. GET_INFO safe_mode true; the banner ends with SAFE-MODE.
        5. RESET (host reason): the storm counter does not count it, and the
           board leaves safe mode.

    Expected values:
        As above.

    Pass criterion (spec 7.4): as specified.
    """
    t0 = time.monotonic()
    m = board.mark()
    board.fault("assert_main")
    board.wait_boot(m, timeout=5.0)
    r = board.crash(0)
    lo, hi = case_block_lines(FI_SRC, "BM_FI_ASSERT_MAIN")
    src = FI_SRC.read_text().splitlines()
    line = next(i for i in range(lo, hi + 1) if "BM_ASSERT" in src[i - 1])
    rec("assert_record", {"pc": f"0x{r['assert_pc']:08x}", "lr": f"0x{r['assert_lr']:08x}",
                          "line": r["assert_line"]}, expected_line=line)
    assert r["reason_name"] == "ASSERT" and r["assert_pc"] and r["assert_lr"]
    assert r["assert_line"] == line
    for _ in range(2):
        m = board.mark()
        board.fault("assert_main")
        board.wait_boot(m, timeout=5.0)
    assert time.monotonic() - t0 < 60.0
    info = board.info()
    rec("safe_mode", info["safe_mode"], banner=board.banners[-1])
    assert info["safe_mode"] and board.banners[-1].endswith("SAFE-MODE")
    board.soft_reset()
    assert not board.info()["safe_mode"]


def _itm_port_bytes(raw, port=1):
    """Payload bytes of ITM software-source packets for one stimulus port."""
    out = bytearray()
    i = 0
    while i < len(raw):
        h = raw[i]
        if h & 0x03 and not h & 0x04:
            size = {1: 1, 2: 2, 3: 4}[h & 0x03]
            if h >> 3 == port:
                out += raw[i + 1:i + 1 + size]
            i += 1 + size
        else:
            i += 1
    return bytes(out)


def test_hil_log_03_swo_matches_uart_records(board, ocd, operator, rec):
    """HIL-LOG-03: SWO output on PB3 decoded with OpenOCD's ITM support.

    Requirements: BM-LOG-07.

    Bench setup:
        SB12 closed (PB3 SWO to the ST-LINK, UM1472 solder bridge table).
        OpenOCD attached (`ocd` fixture) captures the trace through the
        ST-LINK: TPIU in UART (NRZ) mode, trace clock 168 MHz, 2 MHz SWO.

    Procedure:
        1. Configure OpenOCD: stm32f4x.tpiu configure -protocol uart
           -traceclk 168000000 -pin-freq 2000000 -formatter 0 -output
           <log>/swo.bin; enable; itm port 1 on. (Older OpenOCD: tpiu config
           internal <file> uart off 168000000.)
        2. TEST_RUN log_swo 1: the logger also writes every record to ITM
           stimulus port 1, COBS-framed and 0x00-delimited (the LOG frame
           body).
        3. TEST_RUN exti_sw 50 times (100 records from the ISR).
        4. Stop the trace; parse the ITM packets for port 1; split on 0x00
           and COBS-decode; compare with the LOG frame bodies received on
           the UART in the same window.
        5. Power-cycle (debugger attached).

    Expected values:
        The same records, in the same order, on both channels.

    Pass criterion (spec 7.4): same records as the UART channel.
    """
    swo = rec.path("swo.bin")
    out = ocd.cmd(f"stm32f4x.tpiu configure -protocol uart -traceclk 168000000 -pin-freq 2000000 "
                  f"-formatter 0 -output {swo}; stm32f4x.tpiu enable; itm port 1 on")
    if "invalid command" in out:
        ocd.cmd(f"tpiu config internal {swo} uart off 168000000; itm port 1 on")
    board.tr("log_swo", b"\x01")
    m = board.mark()
    for _ in range(50):
        board.tr("exti_sw")
    time.sleep(0.5)
    ocd.cmd("stm32f4x.tpiu disable")
    uart = [f.body for f in framing.FrameReader().feed(board.received_since(m)) if f.type == protocol.LOG]
    stream = _itm_port_bytes(swo.read_bytes())
    swo_recs = []
    for chunk in stream.split(b"\x00"):
        if chunk:
            try:
                swo_recs.append(framing.cobs_decode(chunk))
            except ValueError:
                pass
    rec("uart_records", len(uart))
    rec("swo_records", len(swo_recs))
    assert len(uart) >= 100
    assert swo_recs[-len(uart):] == uart
    board.tr("log_swo", b"\x00")
    ocd.stop()
    operator.power_cycle()


def test_hil_fpu_01_latency_in_three_fpu_cases(board, rec):
    """HIL-FPU-01: interrupt entry latency in the three FPU cases.

    Requirements: BM-FPU-02, BM-FPU-03.

    Bench setup:
        Board only (DWT cycle counter); optionally the analyzer on TP0 for a
        cross-check as in HIL-IRQ-02.

    Procedure:
        1. TEST_RUN fpu_latency: for each case, 1,000 events from a timer
           compare; the ISR's first instruction reads CYCCNT and subtracts
           the CYCCNT captured at the compare event. Cases: (a) no FPU
           context active in the interrupted code; (b) FPU context active,
           ISR uses no FPU instructions; (c) FPU context active, ISR uses the
           FPU (lazy state preservation saves S0 to S15 and FPSCR on the
           ISR's first FPU instruction). Reply: min and max cycles for (a),
           (b), (c), and for (c) the cycles to the end of the first FPU
           instruction.
        2. Record; FPCCR ASPEN and LSPEN stay set (returned as a 7th word).

    Expected values:
        (a) and (b) about the same (12 cycles of hardware entry plus the
        stub): lazy stacking reserves the extended frame but does not save
        it. (c) entry the same; the first FPU instruction pays the save.

    Pass criterion (spec 7.4): cycle counts recorded.
    """
    _st, b = board.tr("fpu_latency", timeout=5.0)
    a_min, a_max, b_min, b_max, c_min, c_max, c_first_fp, fpccr = struct.unpack("<8I", b[:32])
    rec("no_fpu_context", a_min, "cycles", max=a_max)
    rec("fpu_context_isr_no_fpu", b_min, "cycles", max=b_max)
    rec("fpu_context_isr_fpu", c_min, "cycles", max=c_max, first_fp_insn=c_first_fp)
    rec("fpccr", f"0x{fpccr:08x}")
    assert fpccr & (1 << 31) and fpccr & (1 << 30), "ASPEN or LSPEN cleared"
    assert abs(b_min - a_min) <= 4, "entry with an inactive-saved FPU context should cost the same"
    assert c_first_fp > c_min


def test_hil_diag_01_get_info_and_stats_complete(board, rec):
    """HIL-DIAG-01: GET_INFO and STATS report every field, consistently.

    Requirements: BM-RST-04, BM-RST-05, BM-DIAG-01, BM-DIAG-03.

    Bench setup:
        Board only.

    Procedure:
        1. NRST; read the banner, GET_INFO and STATS.
        2. Check GET_INFO has: version, build ID, silicon revision (DEV_ID
           and REV_ID), reset cause and raw RCC_CSR, clock status,
           accelerometer type, RTC clock source, crash count, boot count, BOR
           level, safe-mode flag, CSS event count.
        3. The build ID equals the GNU build ID of the flashed ELF.
        4. The STATS diag block agrees with GET_INFO (cause, raw CSR, boot
           count, crash count, CSS events); the banner agrees too.
        5. STATS has the UART, protocol, log, diag, I2C, CAN and SPI/ACC
           blocks with every field.

    Expected values:
        Reset cause PIN after the NRST; BOR level 0 to 3 as read from the
        option bytes (repo 2 owns the setting).

    Pass criterion (spec 7.4): fields present and consistent.
    """
    line = board.pin_reset()
    info = board.info()
    st = board.stats_named()
    rec("info", info)
    rec("stats_blocks", sorted(st))
    for k in ("version", "build_id", "dev_id", "rev_id", "reset_cause", "rcc_csr", "clock", "accelerometer",
              "rtc_source", "crash_count", "boot_count", "bor_level", "safe_mode", "css_events"):
        assert k in info, f"GET_INFO lacks {k}"
    assert info["version"]
    elf_id = benchlib.bm_crash.elf_build_id(str(board.elf))
    assert elf_id and elf_id.startswith(info["build_id"][:16])
    assert info["reset_cause"] == "PIN"
    assert 0 <= info["bor_level"] <= 3
    d = st["diag"]
    assert protocol.RESET_CAUSES[d["cause"]] == info["reset_cause"]
    assert d["raw_csr"] == info["rcc_csr"] and d["boot_count"] == info["boot_count"]
    assert d["crash_count"] == info["crash_count"] and d["css_events"] == info["css_events"]
    assert f"boot {info['boot_count']}" in line and f"crashes {info['crash_count']}" in line
    for bid, (name, fields) in benchlib.STATS_FIELDS.items():
        assert name in st and len(st[name]) == len(fields), f"STATS block {bid} ({name}) incomplete"
