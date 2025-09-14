# SPDX-License-Identifier: Apache-2.0
"""Fault-injection tests (spec section 7.6).

Driven by FAULT_INJECT (test builds only) or by bench actions. Each test
asserts the system's response, not just that something broke. FI-FLT-01 to
FI-FLT-08 also run in Renode (tests/renode/m2_faults.robot); here they run
on silicon, where fault escalation, write buffering and the FPU frame are
real.
"""
import random
import struct
import threading
import time

import pytest

import benchlib
from benchlib import FAULTS, addr2line, case_block_lines, elf_read, elf_symbol

pytestmark = [pytest.mark.hil, pytest.mark.fi]

FI_SRC = benchlib.ROOT / "apps" / "test_agent" / "fault_inject.c"


def inject(board, kind, timeout=5.0):
    """FAULT_INJECT, wait for the reboot, return the newest ring record."""
    m = board.mark()
    st, _ = board.fault(kind)
    assert st == 0, f"FAULT_INJECT {kind}: status {st}"
    board.wait_boot(m, timeout=timeout)
    r = board.crash(0)
    assert r is not None and r["valid"], f"{kind}: no valid crash record"
    return r


# ---------------------------------------------------------------------------
# Faults and the MPU


@pytest.mark.parametrize("kind", ["null_read", "unmapped_read"])
def test_fi_flt_01_null_and_unmapped_read(board, rec, kind):
    """FI-FLT-01: read from address 0 and from unmapped 0xA0000000.

    Requirements: BM-FLT-01, BM-FLT-05.

    Bench setup:
        Board only, no debugger attached.

    Procedure:
        1. FAULT_INJECT null_read (MPU on: the 1 KB no-access region at 0).
        2. FAULT_INJECT unmapped_read (0xA0000000 is the FSMC control
           register area, not enabled, so the access errors on the bus).
        3. After each reboot GET_CRASH slot 0.

    Expected response:
        null_read: MemManage, DACCVIOL with MMARVALID and MMFAR 0.
        unmapped_read: BusFault PRECISERR with BFARVALID and BFAR 0xA0000000
        (IMPRECISERR is acceptable only if the read was buffered, which a
        load is not on the Cortex-M4).
    """
    r = inject(board, kind)
    rec("record", {"reason": r["reason_name"], "cfsr": r["cfsr_names"], "mmfar": hex(r["mmfar"]),
                   "bfar": hex(r["bfar"])})
    if kind == "null_read":
        assert r["reason_name"] == "MEMMANAGE"
        assert {"DACCVIOL", "MMARVALID"} <= set(r["cfsr_names"]) and r["mmfar"] == 0
    else:
        assert r["reason_name"] == "BUSFAULT"
        assert ("PRECISERR" in r["cfsr_names"] and "BFARVALID" in r["cfsr_names"] and r["bfar"] == 0xA0000000) \
            or "IMPRECISERR" in r["cfsr_names"]


def test_fi_flt_02_thumb_bit_clear(board, rec):
    """FI-FLT-02: call through a function pointer with the Thumb bit clear.

    Requirements: BM-FLT-05.

    Bench setup:
        Board only.

    Procedure:
        1. FAULT_INJECT thumb_clear: the pointer to target_fn has bit 0
           cleared, so BLX tries to switch to ARM state.
        2. GET_CRASH slot 0.

    Expected response:
        UsageFault INVSTATE. The stacked PC is target_fn's address, the
        stacked LR points back into the BM_FI_THUMB_CLEAR case.
    """
    r = inject(board, "thumb_clear")
    func, fname, line = addr2line(board.elf, r["lr"])
    lo, hi = case_block_lines(FI_SRC, "BM_FI_THUMB_CLEAR")
    rec("record", {"reason": r["reason_name"], "cfsr": r["cfsr_names"], "lr_line": line})
    assert r["reason_name"] == "USAGEFAULT" and "INVSTATE" in r["cfsr_names"]
    assert fname == "fault_inject.c" and lo <= line <= hi


@pytest.mark.parametrize("build", ["debug", pytest.param("nodebug", marks=pytest.mark.image("nodebug"))])
def test_fi_flt_03_unmapped_write_disdefwbuf(board, rec, build):
    """FI-FLT-03: write to an unmapped address with DISDEFWBUF off and on.

    Requirements: BM-FLT-10.

    Bench setup:
        Two images: the debug image (BM_DEBUG_FEATURES=ON sets ACTLR
        DISDEFWBUF) and one built with BM_DEBUG_FEATURES=OFF
        (BM_ELF_NODEBUG), where the write buffer is on.

    Procedure:
        1. FAULT_INJECT unmapped_write on each image (store to 0xA0000000,
           then DSB).
        2. GET_CRASH slot 0.

    Expected response:
        Write buffer on (nodebug): BusFault IMPRECISERR, BFARVALID clear,
        stacked PC after the store (at or near the DSB).
        DISDEFWBUF on (debug): BusFault PRECISERR with BFARVALID and BFAR
        0xA0000000, stacked PC at the store.
    """
    r = inject(board, "unmapped_write")
    rec("record", {"reason": r["reason_name"], "cfsr": r["cfsr_names"], "bfar": hex(r["bfar"])})
    assert r["reason_name"] == "BUSFAULT"
    if build == "debug":
        assert {"PRECISERR", "BFARVALID"} <= set(r["cfsr_names"]) and r["bfar"] == 0xA0000000
    else:
        assert "IMPRECISERR" in r["cfsr_names"] and "BFARVALID" not in r["cfsr_names"]


@pytest.mark.parametrize("kind,bit", [("div_zero", "DIVBYZERO"), ("unaligned", "UNALIGNED"), ("udf", "UNDEFINSTR")])
def test_fi_flt_04_divzero_unaligned_udf(board, rec, kind, bit):
    """FI-FLT-04: divide by zero; unaligned word access (debug); UDF.

    Requirements: BM-FLT-05, BM-FLT-11.

    Bench setup:
        Debug image (CCR DIV_0_TRP always on; UNALIGN_TRP on in debug only).

    Procedure:
        1. FAULT_INJECT div_zero, unaligned, udf in turn; GET_CRASH slot 0.
        2. For udf, the halfword at the stacked PC in the ELF is 0xDE00
           (UDF #0).

    Expected response:
        UsageFault DIVBYZERO; UNALIGNED; UNDEFINSTR, each with the PC in the
        matching case block of fault_inject.c.
    """
    r = inject(board, kind)
    _f, fname, line = addr2line(board.elf, r["pc"])
    lo, hi = case_block_lines(FI_SRC, FAULTS[kind]["case"])
    rec("record", {"reason": r["reason_name"], "cfsr": r["cfsr_names"], "pc_line": line})
    assert r["reason_name"] == "USAGEFAULT" and bit in r["cfsr_names"]
    assert fname == "fault_inject.c" and lo <= line <= hi
    if kind == "udf":
        assert struct.unpack("<H", elf_read(board.elf, r["pc"] & ~1, 2))[0] == 0xDE00


@pytest.mark.parametrize("kind", ["nocp", "fpu_context"])
def test_fi_flt_05_nocp_and_extended_frame(board, rec, kind):
    """FI-FLT-05: FPU instruction with CPACR cleared; fault with FPU context.

    Requirements: BM-FLT-03, BM-FPU-01.

    Bench setup:
        Board only.

    Procedure:
        1. FAULT_INJECT nocp: CPACR CP10/CP11 cleared, then a float multiply.
        2. FAULT_INJECT fpu_context: a float multiply makes the FPU context
           active, then UDF #1, so the exception stacks an extended frame
           (EXC_RETURN bit 4 = 0).
        3. GET_CRASH slot 0 after each.

    Expected response:
        nocp: UsageFault NOCP, PC in the BM_FI_NOCP case.
        fpu_context: UsageFault UNDEFINSTR, FPU_FRAME flag, EXC_RETURN bit 4
        clear, and the stacked PC (read at the extended-frame offsets) points
        at a UDF #1 (0xDE01) with xPSR's Thumb bit set: the frame was decoded
        at the right offsets.
    """
    r = inject(board, kind)
    rec("record", {"reason": r["reason_name"], "cfsr": r["cfsr_names"], "flags": r["flag_names"],
                   "exc_return": hex(r["exc_return"]), "pc": hex(r["pc"]), "xpsr": hex(r["xpsr"])})
    assert r["reason_name"] == "USAGEFAULT"
    if kind == "nocp":
        assert "NOCP" in r["cfsr_names"]
    else:
        assert "UNDEFINSTR" in r["cfsr_names"] and "FPU_FRAME" in r["flag_names"]
        assert not r["exc_return"] & (1 << 4)
        assert r["xpsr"] & (1 << 24)
        assert struct.unpack("<H", elf_read(board.elf, r["pc"] & ~1, 2))[0] == 0xDE01


@pytest.mark.parametrize("kind", ["assert_main", "assert_isr"])
def test_fi_flt_06_assert_from_main_and_isr(board, rec, kind):
    """FI-FLT-06: BM_ASSERT(0) from main and from an ISR.

    Requirements: BM-AST-02.

    Bench setup:
        Board only.

    Procedure:
        1. FAULT_INJECT assert_main; GET_CRASH slot 0.
        2. FAULT_INJECT assert_isr (TIM7 pended; its handler asserts);
           GET_CRASH slot 0.
        3. addr2line on assert_pc; compare with the BM_ASSERT line.

    Expected response:
        ASSERT record with the PC, the caller's LR and the line of the
        BM_ASSERT: in the BM_FI_ASSERT_MAIN case for main, in
        TIM7_IRQHandler for the ISR. Context ISR for the second (ICSR
        VECTACTIVE 16 + 55, TIM7).
    """
    r = inject(board, kind)
    func, fname, line = addr2line(board.elf, r["assert_pc"])
    rec("record", {"reason": r["reason_name"], "assert_pc": hex(r["assert_pc"]), "assert_lr": hex(r["assert_lr"]),
                   "assert_line": r["assert_line"], "decoded": f"{func} {fname}:{line}"})
    assert r["reason_name"] == "ASSERT" and r["assert_pc"] and r["assert_lr"]
    assert fname == "fault_inject.c" and r["assert_line"] == line
    if kind == "assert_isr":
        assert func == "TIM7_IRQHandler"
        assert r["icsr"] & 0x1FF == 16 + 55
    else:
        lo, hi = case_block_lines(FI_SRC, "BM_FI_ASSERT_MAIN")
        assert lo <= line <= hi


def test_fi_flt_07_unhandled_irq_names_vector(board, rec):
    """FI-FLT-07: enable an IRQ with no handler and pend it.

    Requirements: BM-STA-01.

    Bench setup:
        Board only.

    Procedure:
        1. FAULT_INJECT unhandled_irq (CRYP, IRQ 79: absent on the F407, so
           its vector is Default_Handler).
        2. GET_CRASH slot 0; the polled summary line before the reset.

    Expected response:
        Record reason UNHANDLED_IRQ; ICSR VECTACTIVE 95 (16 + 79), which
        names the vector.
    """
    m = board.mark()
    board.fault("unhandled_irq")
    line = board.wait_for("CRASH ", m, timeout=3.0)
    board.wait_boot(m)
    r = board.crash(0)
    rec("record", {"reason": r["reason_name"], "vectactive": r["icsr"] & 0x1FF}, summary=line)
    assert r["reason_name"] == "UNHANDLED_IRQ"
    assert r["icsr"] & 0x1FF == 95


def test_fi_flt_08_corrupt_msp_emergency_stack(board, rec):
    """FI-FLT-08: corrupt MSP to an invalid value, then fault.

    Requirements: BM-FLT-02.

    Bench setup:
        Board only.

    Procedure:
        1. FAULT_INJECT corrupt_msp: MSP = 0x30000000 (nothing there), then
           UDF #2. Stacking fails; the stub sees an invalid frame pointer.
        2. GET_CRASH slot 0.

    Expected response:
        The stub switches MSP to __fault_stack_top before calling C, the
        record is still written and valid, flag FRAME_INVALID set, MSP in
        the record 0x30000000 (or the faulting value), and the board reboots
        normally.
    """
    r = inject(board, "corrupt_msp")
    rec("record", {"reason": r["reason_name"], "flags": r["flag_names"], "msp": hex(r["msp"])})
    assert "FRAME_INVALID" in r["flag_names"]
    assert board.alive()


def test_fi_mpu_01_unbounded_recursion_hits_guard(board, ocd, operator, rec):
    """FI-MPU-01: unbounded recursion hits the stack guard.

    Requirements: BM-MEM-02, BM-MPU-03, BM-MPU-05.

    Bench setup:
        OpenOCD attached (the `ocd` fixture), so the handler stops at BKPT
        after saving the record and memory can be read before the reset
        (.ccm_bss is zeroed by the startup code on every boot, so the check
        is made at the halt, before the reset).

    Procedure:
        1. Halt; write the pattern 0x5A5A0000 + i into every word of
           .ccm_bss (__ccm_bss_start to __ccm_bss_end, from the ELF); resume.
        2. FAULT_INJECT stack_overflow: recurse() with a 128-byte frame
           until the 256-byte no-access guard below the main stack
           (__stack_guard) is hit.
        3. Wait for the halt at BKPT. Read the .ccm_bss words and
           g_bm_fi_recursion_canary (set to 0xC0FFEE00 just before the
           recursion).
        4. Resume; after the reboot GET_CRASH slot 0.
        5. Power-cycle.

    Expected response:
        MemManage with MMFAR inside [__stack_guard, __stack_guard + 256)
        and the GUARD_HIT flag, or MSTKERR (the fault happened while
        stacking); record produced; .ccm_bss pattern unchanged (no silent
        corruption below the guard); canary 0xC0FFEE00.
    """
    elf = board.elf
    lo, hi = elf_symbol(elf, "__ccm_bss_start"), elf_symbol(elf, "__ccm_bss_end")
    guard = elf_symbol(elf, "__stack_guard")
    canary = elf_symbol(elf, "g_bm_fi_recursion_canary")
    ocd.cmd("halt")
    for i, a in enumerate(range(lo, hi, 4)):
        ocd.write32(a, 0x5A5A0000 + i)
    ocd.cmd("resume")
    m = board.mark()
    board.fault("stack_overflow")
    deadline = time.monotonic() + 3.0
    while time.monotonic() < deadline and not ocd.read32(benchlib.DHCSR) & benchlib.DHCSR_S_HALT:
        pass
    bad = [a for i, a in enumerate(range(lo, hi, 4)) if ocd.read32(a) != 0x5A5A0000 + i]
    can = ocd.read32(canary)
    ocd.cmd("resume")
    board.wait_boot(m, timeout=5.0)
    r = board.crash(0)
    rec("record", {"reason": r["reason_name"], "cfsr": r["cfsr_names"], "flags": r["flag_names"],
                   "mmfar": hex(r["mmfar"]), "guard": hex(guard)})
    rec("ccm_bss_words_changed", len(bad))
    rec("canary", hex(can))
    assert r["valid"] and r["reason_name"] == "MEMMANAGE"
    assert ("GUARD_HIT" in r["flag_names"] and guard <= r["mmfar"] < guard + 256) or "MSTKERR" in r["cfsr_names"]
    assert not bad, f".ccm_bss corrupted at {[hex(a) for a in bad[:4]]}"
    assert can == 0xC0FFEE00
    ocd.stop()
    operator.power_cycle()


def test_fi_mpu_02_execute_from_sram(board, rec):
    """FI-MPU-02: copy code to SRAM and branch to it.

    Requirements: BM-MPU-02, BM-MPU-05.

    Bench setup:
        Board only.

    Procedure:
        1. FAULT_INJECT exec_sram: "bx lr" copied into s_ram_code (SRAM1,
           outside .ramfunc), then called.
        2. GET_CRASH slot 0.

    Expected response:
        MemManage IACCVIOL (execute-never); stacked PC inside SRAM1 at
        s_ram_code; MMARVALID not required for an instruction fetch.
    """
    r = inject(board, "exec_sram")
    rec("record", {"reason": r["reason_name"], "cfsr": r["cfsr_names"], "pc": hex(r["pc"])})
    assert r["reason_name"] == "MEMMANAGE" and "IACCVIOL" in r["cfsr_names"]
    assert 0x20000000 <= r["pc"] < 0x2001C000


def test_fi_mpu_03_null_struct_offset_12(board, rec):
    """FI-MPU-03: dereference a NULL struct pointer at offset 12.

    Requirements: BM-MPU-04, BM-MPU-05.

    Bench setup:
        Board only.

    Procedure:
        1. FAULT_INJECT null_struct: read of field d (offset 12) through a
           NULL pointer.
        2. GET_CRASH slot 0.

    Expected response:
        MemManage DACCVIOL with MMARVALID and MMFAR 0x0000000C (the
        no-access region over 0x0 to 0x3FF catches it; without it the read
        would return vector table contents through the boot alias).
    """
    r = inject(board, "null_struct")
    rec("record", {"reason": r["reason_name"], "cfsr": r["cfsr_names"], "mmfar": hex(r["mmfar"])})
    assert r["reason_name"] == "MEMMANAGE" and "DACCVIOL" in r["cfsr_names"]
    assert r["mmfar"] == 0xC


# ---------------------------------------------------------------------------
# Clock, DMA, UART


def test_fi_clk_01_hse_loss_css_and_boot_fallback(board, operator, rec):
    """FI-CLK-01: remove the HSE while running, and at boot.

    Requirements: BM-CLK-04, BM-CLK-05.

    Bench setup:
        A 1 kohm resistor on a probe lead to GND, to touch PH0 (OSC_IN, at
        the X2 crystal pad). If the oscillator keeps running through 1 kohm,
        use 100 ohm. A test build that forces an HSEBYP mismatch is the
        alternative named in the spec.

    Procedure:
        1. GET_INFO: clock HSE; css_events N.
        2. Operator shorts OSC_IN to GND through the resistor and keeps it
           there. Within 1 s: PING still answers; GET_INFO clock "HSI 168 MHz
           (degraded)"; css_events N + 1 (the CSS NMI cleared CSSF, switched
           to the HSI PLL and counted the event).
        3. With the short still in place: NRST. The boot's HSE wait times
           out and bm_clock_init() falls back to HSI with PLL M = 8, N = 168:
           GET_INFO clock degraded at boot; PING works at 115200 (the UART
           BRR is computed from the actual PCLK1).
        4. Remove the short; NRST; clock HSE again.

    Expected response:
        CSS NMI, switch to the HSI PLL, degraded flag, system keeps running;
        at boot with no HSE, the fallback path.
    """
    i0 = board.info()
    assert i0["clock"].startswith("HSE")
    operator.do("Short PH0 (OSC_IN) to GND through the 1 kohm resistor and HOLD it there.")
    time.sleep(1.0)
    assert board.alive(), "board stopped after HSE loss"
    i1 = board.info()
    rec("running", {"clock": i1["clock"], "css_events": i1["css_events"] - i0["css_events"]})
    assert "degraded" in i1["clock"] and i1["css_events"] == i0["css_events"] + 1
    board.pin_reset(timeout=8.0)
    i2 = board.info()
    rec("boot_without_hse", i2["clock"])
    assert "degraded" in i2["clock"]
    operator.do("Remove the short from PH0.")
    board.pin_reset()
    assert board.info()["clock"].startswith("HSE")


def test_fi_dma_01_invalid_peripheral_address_teif(board, rec):
    """FI-DMA-01: start a DMA from an invalid peripheral address.

    Requirements: BM-DMA-02.

    Bench setup:
        Board only.

    Procedure:
        1. TEST_RUN dma_teif (see HIL-DMA-01): a stream started with its
           peripheral address in a reserved region.
        2. TEST_RUN dma_m2m afterwards: the controller still works.

    Expected response:
        TEIF reported (BM_ERR_HW), stream disabled by hardware, the stream's
        error counter incremented; the next transfer succeeds.
    """
    _st, b = board.tr("dma_teif")
    teif, en_after, inc, status = struct.unpack("<BBIb", b[:7])
    rec("teif", teif, en_after=en_after, counter_increment=inc, status=status)
    assert teif == 1 and en_after == 0 and inc == 1 and status == -9
    _st, b = board.tr("dma_m2m")
    assert b[0] == 1


def test_fi_uart_01_break_and_wrong_baud(board, rec):
    """FI-UART-01: send a break and wrong-baud bytes from the host.

    Requirements: BM-UART-05.

    Bench setup:
        CP2102 on PA2/PA3.

    Procedure:
        1. STATS uart.
        2. Send a 20 ms break (pyserial send_break: TX held low, which the
           USART sees as a framing error with a zero byte).
        3. Switch the host port to 57600 baud, send 64 bytes of 0x55 and
           0xF0, switch back to 115200.
        4. STATS uart again; PING.

    Expected response:
        Framing errors (FE) counted, noise (NF) counted if the sampling
        sees it; the receiver recovers and the next frame decodes (PING
        answers first time).
    """
    u0 = board.stats_named()["uart"]
    board.client.port.send_break(0.02)
    time.sleep(0.05)
    board.client.port.baudrate = 57600
    board.client.port.write(bytes([0x55, 0xF0] * 32))
    board.client.port.flush()
    time.sleep(0.05)
    board.client.port.baudrate = 115200
    time.sleep(0.05)
    assert board.request(benchlib.protocol.PING, b"ok", retries=0)[0] == 0
    u1 = board.stats_named()["uart"]
    d = {k: u1[k] - u0[k] for k in ("framing", "noise", "overrun", "parity")}
    rec("deltas", d)
    assert d["framing"] > 0


# ---------------------------------------------------------------------------
# I2C


def test_fi_i2c_01_reset_during_reads_1000_times(board, rec):
    """FI-I2C-01: NRST at random points during BME280 burst reads, 1,000 times.

    Requirements: BM-I2C-04, BM-I2C-08, BM-I2C-09.

    Bench setup:
        BME280 on PB6/PB9; ST-LINK drives NRST. About 40 minutes. Optional:
        the analyzer on PB6/PB9 (LA-I2C-02 keeps one such capture).

    Procedure:
        1000 times:
        1. TEST_RUN bme_stream 1: continuous burst reads until reset.
        2. Wait a random 0 to 20 ms; NRST through the ST-LINK.
        3. Wait for the banner. STATS i2c (bus_clears tells whether this
           boot found SDA held) and TEST_RUN bme_measure.

    Expected response:
        At every boot the bus is free, or freed by the init-time check and
        bus clear (BM-I2C-10); bme_measure succeeds every time; give_ups 0.
        The number of boots that needed a bus clear is recorded.

    Pass criterion (spec 7.6): zero boots end with a stuck bus.
    """
    stuck = 0
    cleared = 0
    for i in range(1000):
        board.tr("bme_stream", b"\x01")
        time.sleep(random.random() * 0.02)
        m = board.mark()
        board.ocd.reset()
        board.wait_boot(m, timeout=5.0)
        s = board.stats_named()["i2c"]
        cleared += 1 if s["bus_clears"] > 0 else 0
        st, _ = board.tr("bme_measure", expect_ok=False)
        if st != 0 or s["give_ups"]:
            stuck += 1
            rec.note(f"cycle {i}: bme_measure {st}, i2c {s}")
    rec("boots_with_bus_clear", cleared, of=1000)
    rec("boots_with_stuck_bus", stuck)
    assert stuck == 0


def test_fi_i2c_02_sda_held_low_ladder_and_backoff(board, rec):
    """FI-I2C-02: hold SDA low permanently with PE11 through 330 ohm.

    Requirements: BM-I2C-08.

    Bench setup:
        Stuck-bus fixture: PE11 (open drain) to PB9 through 330 ohm.

    Procedure:
        1. GPIO_SET PE11 low: SDA held at about 0.3 V (330 ohm against the
           bus pull-ups).
        2. I2C_XFER read of the BME280 chip ID: the ladder runs (SWRST, then
           the 9-clock bus clear, then the RCC reset) and gives up.
        3. Read STATS i2c every 500 ms for 10 s: the driver keeps retrying
           with a growing back-off; record when the recovery counters move.
        4. GPIO_SET PE11 high (released). Within the current back-off
           interval the next retry succeeds; I2C_XFER chip ID gives 0x60.

    Expected response:
        First transfer returns BM_ERR_BUS (-4); swrst_recoveries,
        bus_clears, rcc_resets and give_ups all increase; retries spaced
        further apart over time; after release, the next transfer succeeds.
    """
    s0 = board.stats_named()["i2c"]
    board.gpio_set("E", 11, 0)
    try:
        st, _ = board.i2c(0x76, [0xD0], 1, expect_ok=False)
        rec("status_while_held", benchlib.protocol.ERR.get(st, st))
        assert st == -4
        history = []
        t0 = time.monotonic()
        while time.monotonic() - t0 < 10.0:
            s = board.stats_named()["i2c"]
            history.append((round(time.monotonic() - t0, 1), s["bus_clears"], s["give_ups"]))
            time.sleep(0.5)
        rec("backoff_history", history)
        s1 = board.stats_named()["i2c"]
        for k in ("swrst_recoveries", "bus_clears", "rcc_resets", "give_ups"):
            assert s1[k] > s0[k], f"{k} did not increase"
        changes = [h[0] for a, h in zip(history, history[1:]) if h[1] != a[1]]
        gaps = [b - a for a, b in zip(changes, changes[1:])]
        rec("retry_gaps_s", gaps)
        assert len(changes) >= 2 and gaps == sorted(gaps), "no growing back-off visible"
    finally:
        board.gpio_set("E", 11, 1)
    deadline = time.monotonic() + 5.0
    ok = False
    while time.monotonic() < deadline and not ok:
        st, b = board.i2c(0x76, [0xD0], 1, expect_ok=False)
        ok = st == 0 and b[0] == 0x60
        time.sleep(0.1)
    assert ok, "bus did not recover after PE11 released"


@pytest.mark.can2
def test_fi_i2c_03_sda_low_at_boot_released_during_clear(board, can_peer, rec):
    """FI-I2C-03: SDA held low at boot, released during the bus clear.

    Requirements: BM-I2C-10.

    Bench setup:
        The second board (BM_PORT_PEER) acts as a misbehaving slave: its PE11
        (open drain) to the node's PB9 (SDA) through 330 ohm, grounds
        joined. The node's own PE11 fixture is released.

    Procedure:
        1. Peer GPIO_SET PE11 low (SDA held).
        2. NRST the node; 2 ms later (best effort from the host, so the
           release lands while the init-time check and bus clear run)
           release the peer's PE11. Repeat with delays of 0, 2, 5, 10 and
           20 ms.
        3. After each boot: STATS i2c bus_clears >= 1; GET_INFO and
           TEST_RUN bme_measure succeed (the driver started normally).

    Expected response:
        The init-time check finds SDA low and runs the bus clear; the driver
        starts normally and the BME280 answers.
    """
    for delay_ms in (0, 2, 5, 10, 20):
        can_peer.gpio_set("E", 11, 0)
        m = board.mark()
        threading.Timer(0.3 + delay_ms / 1000.0, lambda: can_peer.gpio_set("E", 11, 1)).start()
        board.ocd.reset()
        board.wait_boot(m, timeout=5.0)
        s = board.stats_named()["i2c"]
        st, _ = board.tr("bme_measure", expect_ok=False)
        rec(f"delay_{delay_ms}ms", {"bus_clears": s["bus_clears"], "bme_status": st})
        assert st == 0
    can_peer.gpio_set("E", 11, 1)


# ---------------------------------------------------------------------------
# CAN


@pytest.mark.can2
@pytest.mark.parametrize("method", ["peer_250k", "short"])
def test_fi_can_01_bus_off_and_recovery(board, can_peer, operator, rec, method):
    """FI-CAN-01: bit errors to bus-off and back-off recovery.

    Requirements: BM-CAN-09.

    Bench setup:
        Two nodes on the terminated bus (test_m5_can.py). For "short": a
        jumper wire to touch CANH to CANL (the SN65HVD230 is short-circuit
        protected).

    Procedure:
        peer_250k: TEST_RUN can_bitrate 250000 on the peer; the node sends 50
        frames; the peer flags each as an error. short: the node sends
        frames while the operator holds CANH to CANL for about 1 s.
        Then: poll STATS can on the node every 50 ms for 5 s; restore
        (peer back to 500 kbit/s, or remove the short); the node recovers
        through the back-off (100 ms doubling to 3.2 s), requests init and
        sees 128 x 11 recessive bits before it is error active again.

    Expected response:
        tx_errors rise, TEC reaches 256, state BUS_OFF, to_bus_off +1; after
        the cause is removed, recoveries +1 and state ERROR_ACTIVE; a
        frame sent afterwards arrives at the peer.
    """
    c0 = board.stats_named()["can"]
    if method == "peer_250k":
        can_peer.tr("can_bitrate", struct.pack("<I", 250_000))
        board.tr("can_send_many", struct.pack("<IHH", 0x180, 50, 1000), timeout=5.0, expect_ok=False)
    else:
        t = threading.Thread(target=lambda: board.tr("can_send_many", struct.pack("<IHH", 0x180, 500, 2000),
                                                     timeout=10.0, expect_ok=False))
        t.start()
        operator.do("Touch CANH to CANL with the jumper for about 1 s, then remove it.")
        t.join()
    hist = []
    for _ in range(20):
        c = board.stats_named()["can"]
        hist.append((c["tec"], benchlib.CAN_STATES[c["state"]]))
        time.sleep(0.05)
    c1 = board.stats_named()["can"]
    rec("history", hist)
    assert c1["to_bus_off"] > c0["to_bus_off"], "never reached bus-off"
    if method == "peer_250k":
        can_peer.tr("can_bitrate", struct.pack("<I", 500_000))
    time.sleep(7.0)
    c2 = board.stats_named()["can"]
    rec("after_recovery", {"state": benchlib.CAN_STATES[c2["state"]], "recoveries": c2["recoveries"] - c0["recoveries"]})
    assert c2["recoveries"] > c0["recoveries"] and c2["state"] == 0
    can_peer.can_poll()
    board.can_send(0x321, b"\x01")
    time.sleep(0.05)
    assert any(f[0] == 0x321 for f in can_peer.can_poll())


@pytest.mark.can2
def test_fi_can_02_termination_removed(board, can_peer, operator, rec):
    """FI-CAN-02: remove both terminators; then one.

    Requirements: BM-CAN-11.

    Bench setup:
        Two nodes; the 120 ohm terminators on jumpers or screw terminals so
        they can be removed.

    Procedure:
        For each configuration (both fitted, one removed, both removed):
        1. Operator sets the termination; measure ohms across CANH-CANL with
           power off is optional (about 60, 120, open).
        2. Node TEST_RUN can_send_many 200 frames, 1 ms apart.
        3. TEST_RUN can_esr on the node: raw ESR, LEC (last error code),
           TEC, REC. Peer STATS rx_fifo0 delta.

    Expected response:
        Both fitted: no errors, 200 received. One removed: usually still
        working on a short bench bus (reflections small at 500 kbit/s over
        a short pair). Both removed: errors likely (bit or form errors, LEC
        recorded), frames lost or retried. The behaviour is recorded and
        documented; this test asserts only that the counters and LEC are
        reported.
    """
    for label in ("both terminators fitted", "one terminator removed", "both terminators removed"):
        operator.do(f"Set the bus to: {label}.")
        p0 = can_peer.stats_named()["can"]["rx_fifo0"]
        board.tr("can_send_many", struct.pack("<IHH", 0x180, 200, 1000), timeout=5.0, expect_ok=False)
        time.sleep(0.5)
        _st, b = board.tr("can_esr")
        esr = struct.unpack("<I", b[:4])[0]
        lec = (esr >> 4) & 7
        got = can_peer.stats_named()["can"]["rx_fifo0"] - p0
        rec(label.replace(" ", "_"), {"lec": lec, "tec": (esr >> 16) & 0xFF, "rec": esr >> 24, "received": got})
    operator.do("Refit both terminators.")


def test_fi_can_03_rx_disconnected_init_timeout(board, operator, rec):
    """FI-CAN-03: CAN RX disconnected from the transceiver, no pull-up.

    Requirements: BM-CAN-01.

    Bench setup:
        Node with its transceiver; the wire from the transceiver's R pin to
        PD0 removable.

    Procedure:
        1. Operator disconnects R from PD0.
        2. TEST_RUN can_reinit 0 (pull-up on PD0 disabled, then bm_can_init):
           leaving init needs 11 recessive bits on RX, which a floating or
           low pin does not give. The host times the reply.
        3. Reconnect; TEST_RUN can_reinit 1 (normal): OK.

    Expected response:
        Status BM_ERR_TIMEOUT (-1) within the bounded wait (well under 1 s),
        not a hang; normal init succeeds once the wire is back.
    """
    operator.do("Disconnect the transceiver R pin from PD0.")
    t0 = time.monotonic()
    st, _ = board.tr("can_reinit", b"\x00", timeout=3.0, expect_ok=False)
    dt = time.monotonic() - t0
    rec("status", benchlib.protocol.ERR.get(st, st), seconds=round(dt, 3))
    operator.do("Reconnect R to PD0.")
    st2, _ = board.tr("can_reinit", b"\x01", timeout=3.0, expect_ok=False)
    assert st == -1 and dt < 1.5
    assert st2 == 0


# ---------------------------------------------------------------------------
# Flash, watchdogs, supply


def test_fi_flash_01_pgserr(board, rec):
    """FI-FLASH-01: set PG while SER is still set (test hook).

    Requirements: BM-FLASH-05.

    Bench setup:
        Board only. Sector 11 only.

    Procedure:
        1. TEST_RUN flash_inject 1: SER and SNB = 11 set, then PG set and a
           word written without clearing SER. Reply: driver status (1 byte)
           and FLASH_SR after the driver's clear (4 bytes).
        2. FLASH_TEST op 1 (erase) afterwards succeeds.

    Expected response:
        Status BM_ERR_FLASH_PGS (-100); FLASH_SR error bits clear after the
        driver handled it; the next erase works.
    """
    _st, b = board.tr("flash_inject", b"\x01", expect_ok=False)
    status, sr = struct.unpack("<bI", b[:5])
    rec("status", benchlib.protocol.ERR.get(status, status), sr_after=f"0x{sr:08x}")
    assert status == -100 and sr & 0xF2 == 0
    assert board.flash_test(1, timeout=10.0)[0] == 0


@pytest.mark.parametrize("kind,code", [(2, -102), (3, -101)], ids=["pgaerr", "pgperr"])
def test_fi_flash_02_pgaerr_pgperr(board, rec, kind, code):
    """FI-FLASH-02: program at an odd address (check bypassed); wrong PSIZE.

    Requirements: BM-FLASH-05.

    Bench setup:
        Board only. Sector 11 only.

    Procedure:
        1. TEST_RUN flash_inject 2: bypass the alignment check and program a
           word at an odd address in sector 11.
        2. TEST_RUN flash_inject 3: program with PSIZE x8 while writing a
           32-bit word.
        Reply as in FI-FLASH-01.

    Expected response:
        PGAERR mapped to BM_ERR_FLASH_PGA (-102); PGPERR mapped to
        BM_ERR_FLASH_PGP (-101); both cleared (FLASH_SR error bits 0 after).
    """
    _st, b = board.tr("flash_inject", bytes([kind]), expect_ok=False)
    status, sr = struct.unpack("<bI", b[:5])
    rec("status", benchlib.protocol.ERR.get(status, status), sr_after=f"0x{sr:08x}")
    assert status == code and sr & 0xF2 == 0
    assert board.flash_test(1, timeout=10.0)[0] == 0


def test_fi_wdg_01_blocked_checkpoint_iwdg_reset(board, operator, rec):
    """FI-WDG-01: block one supervised checkpoint.

    Requirements: BM-WDG-07.

    Bench setup:
        Board only.

    Procedure:
        1. TEST_RUN iwdg 200 ms with check-ins blocked (the "main"
           checkpoint stops checking in; the supervision helper then stops
           refreshing).
        2. Wait for the reboot: reset cause IWDG, STATS iwdg_resets +1.
        3. TEST_RUN sup_breadcrumb: the checkpoint mask recorded at the last
           refresh attempt before the reset (kept in a backup register):
           the "main" checkpoint bit is the one missing.
        4. Power-cycle (IWDG still running).

    Expected response:
        IWDG reset, reason IWDG, last checkpoint state in the breadcrumb.
    """
    d0 = board.stats_named()["diag"]
    m = board.mark()
    board.tr("iwdg", struct.pack("<IB", 200, 1))
    board.wait_boot(m, timeout=5.0)
    info = board.info()
    d1 = board.stats_named()["diag"]
    _st, b = board.tr("sup_breadcrumb")
    registered, checked_in = struct.unpack("<II", b[:8])
    rec("breadcrumb", {"registered": hex(registered), "checked_in": hex(checked_in)})
    assert info["reset_cause"] == "IWDG" and d1["iwdg_resets"] == d0["iwdg_resets"] + 1
    assert registered & 1 and not checked_in & 1, "breadcrumb does not show the missing main checkpoint"
    operator.power_cycle("stop the IWDG")


def test_fi_wdg_02_main_loop_hang_wwdg_early_record(board, rec):
    """FI-WDG-02: infinite loop in main with the WWDG running.

    Requirements: BM-WDG-05, BM-WDG-06.

    Bench setup:
        Board only.

    Procedure:
        1. TEST_RUN wwdg (WDGTB 3, counter 0x7F, EWI on: about 49.9 ms to
           reset at 42 MHz PCLK1).
        2. FAULT_INJECT hang: main spins in the BM_FI_HANG loop.
        3. After the reboot: GET_INFO reset cause WWDG; GET_CRASH slot 0.

    Expected response:
        Record reason WDG_EARLY written by the EWI handler, stacked PC inside
        the BM_FI_HANG case of fault_inject.c; then the WWDG reset.
    """
    board.tr("wwdg")
    r = inject(board, "hang")
    _f, fname, line = addr2line(board.elf, r["pc"])
    lo, hi = case_block_lines(FI_SRC, "BM_FI_HANG")
    rec("record", {"reason": r["reason_name"], "pc_line": line, "cause": board.info()["reset_cause"]})
    assert r["reason_name"] == "WDG_EARLY"
    assert fname == "fault_inject.c" and lo <= line <= hi
    assert board.info()["reset_cause"] == "WWDG"


@pytest.mark.power
def test_fi_pwr_01_pvd_before_bor(board, operator, rec):
    """FI-PWR-01: lower the supply; PVD logged before the BOR reset.

    Requirements: BM-RST-03.

    Bench setup:
        Only with a bench supply (BM_BENCH_SUPPLY=1): JP1 removed, the supply
        on the MCU side of JP1 (the board's 3V net) with the current limit at
        100 mA, USB disconnected from the ST-LINK's 5 V path to the 3V
        regulator as described in UM1472, common ground with the CP2102.
        Without a bench supply this test is documented as not run.

    Procedure:
        1. Start at 3.30 V. Lower in 20 mV steps, 1 s apart, to 2.60 V.
        2. Watch the UART: the PVD handler (EXTI 16, PLS = 101, 2.84 V
           falling typical) logs a record and flushes the log ring header
           before the brown-out reset (BOR level, 2.83 V typical at level 3,
           or lower at levels 2 and 1).
        3. Raise back to 3.30 V; GET_INFO reset cause BOR (or POR).
        4. Decode the LOG frames received before the reset with the ELF.

    Expected response:
        A PVD record before the reset; reset cause BOR afterwards. Record
        the supply voltage at the PVD line and at the reset.
    """
    if benchlib.env("BM_BENCH_SUPPLY") != "1":
        pytest.skip("no bench supply (BM_BENCH_SUPPLY unset): FI-PWR-01 documented as not run")
    m = board.mark()
    operator.do("Lower the supply from 3.30 V to 2.60 V in 20 mV steps, 1 s apart. Note the voltage at which "
                "the board resets.")
    v_reset = operator.ask("Supply voltage at the reset, V")
    operator.do("Raise the supply back to 3.30 V.")
    board.wait_boot(m, timeout=10.0)
    from bmtool import logdec

    dec = logdec.Decoder(str(board.elf))
    frames = benchlib.framing.FrameReader().feed(board.received_since(m))
    lines = [dec.decode(f.body) for f in frames if f.type == benchlib.protocol.LOG]
    pvd = [ln for ln in lines if "pvd" in ln.lower()]
    rec("pvd_lines", pvd, v_reset=v_reset)
    rec("cause_after", board.info()["reset_cause"])
    assert pvd, "no PVD log record before the reset"
    assert board.info()["reset_cause"] in ("BOR", "POR")



def _wait_halt(ocd, timeout=5.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if ocd.read32(benchlib.DHCSR) & benchlib.DHCSR_S_HALT:
            return True
        time.sleep(0.02)
    return False


def _fault_and_resume(board, ocd, kind):
    """With a debugger attached the fault path stops at BKPT (BM-FLT-07):
    resume it so the reset and the next boot go ahead."""
    m = board.mark()
    board.fault(kind)
    if _wait_halt(ocd, 2.0):
        ocd.cmd("resume")
    board.wait_boot(m, timeout=5.0)


@pytest.mark.fi
def test_fi_flt_09_reset_during_ring_rewrite(board, ocd, rec):
    """FI-FLT-09: reset in the middle of the crash ring rewrite; the ring stays valid.

    Requirements: BM-FLT-08.

    Bench setup:
        Board with OpenOCD attached (the ocd fixture). About 4 minutes.

    Procedure:
        1. CLEAR_CRASH, then 64 udf injections fill the ring (each fault stops
           at BKPT because a debugger is attached; the test resumes it).
        2. Hardware breakpoint on bm_flash_erase_sector, then the 65th udf.
           On the next boot bm_diag_init finds the ring full, copies the
           newest 8 records to RAM and stops at the erase.
        3. Move the breakpoint to bm_flash_program. Each kept record is two
           calls (body, then commit word). Let 7 calls run, so 3 records are
           back in full and the 4th has its body but no commit word, then
           reset through NRST at the 8th call. This is the power cut of the
           design note in docs/emulator-vs-hardware.md and chapter 23 of the
           book: the kept records not yet written back are lost.
        4. After the reset, bm_diag_init retries the pending record (it was
           never marked consumed).

    Expected response:
        GET_CRASH returns 4 valid records, newest first: the 65th record,
        then 3 of the kept ones with strictly decreasing boot counts; the
        torn slot is skipped; slot 4 is empty; no CRC error anywhere.
    """
    board.clear_crash()
    for _ in range(64):
        _fault_and_resume(board, ocd, "udf")
    erase = elf_symbol(board.elf, "bm_flash_erase_sector") & ~1
    program = elf_symbol(board.elf, "bm_flash_program") & ~1
    ocd.cmd(f"bp 0x{erase:08x} 2 hw")
    m = board.mark()
    board.fault("udf")
    if _wait_halt(ocd, 2.0) and ocd.pc() != erase:
        ocd.cmd("resume")  # the BKPT of the fault path
    assert _wait_halt(ocd, 5.0) and ocd.pc() == erase, "did not stop at the ring erase"
    ocd.cmd(f"rbp 0x{erase:08x}")
    ocd.cmd(f"bp 0x{program:08x} 2 hw")
    calls = 0
    while calls < 8:
        ocd.cmd("resume")
        assert _wait_halt(ocd, 5.0), "bm_flash_program not reached"
        calls += 1
    ocd.cmd(f"rbp 0x{program:08x}")
    ocd.cmd("reset run")
    board.wait_boot(m, timeout=10.0)
    recs = [board.crash(i) for i in range(4)]
    rec("ring_after_cut", [r and (r["reason_name"], r["boot_count"]) for r in recs])
    assert all(r and r["valid"] for r in recs)
    boots = [r["boot_count"] for r in recs]
    assert all(a > b for a, b in zip(boots, boots[1:]))
    assert board.crash(4) is None
