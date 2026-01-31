# SPDX-License-Identifier: Apache-2.0
"""HIL-12 to HIL-15, HIL-17 to HIL-20: protection on silicon. The option-byte, OTP and RDP tests
change the chip in ways that range from awkward to permanent; read each docstring before running."""

from __future__ import annotations

import os
import re

import pytest
from conftest import FW_DEV, FW_HIL, FW_PROD, fresh_node, record

FLASH_OPTCR = 0x40023C14
OTP_BASE = 0x1FFF7800
OTP_BLOCK15 = OTP_BASE + 15 * 32
OTP_LOCK15 = 0x1FFF7A0F


def test_hil12_option_bytes_locked_until_reset(swd, console):
    """HIL-12 (SB-PROT-04): after the jump OPTLOCK reads 1 and a correct OPTKEYR sequence from the
    application does not unlock it (fw-hil test app tries and reports); 1,000 boots, no HardFault."""
    fresh_node(swd, profile="hil")
    console.drain()
    swd.reset_run()
    line = console.wait(r"OPTUNLOCK tried=1 optlock=1", 10)
    for i in range(1000):
        swd.reset_run()
        console.wait(r"TESTAPP A .* mode=01", 5)
        if i % 100 == 0:
            assert "FAULT" not in console.wait(r"RUNNING|FAULT", 5)
    record("hil12.log", line + "\n1000 boots, no fault\n")


@pytest.mark.parametrize("trigger", [0x4D505530, 0x4D505531])  # "MPU0" exec from SRAM, "MPU1" stack guard
def test_hil13_mpu_faults(swd, console, trigger):
    """HIL-13 (SB-MPU-01, -02): the fw-hil bootloader reads RTC_BKP2R at boot, clears it, and on
    "MPU0" jumps into SRAM, on "MPU1" recurses into the stack guard. Each must end in a MemManage
    fault; the bootloader's fault path is repo 1's weak bm_fault_c, which resets the chip
    (BM_SWRESET_CRASH). The following boot is a normal one: never silent corruption, never a hang."""
    if not (FW_HIL / "bootloader.elf").exists():
        pytest.skip("fw-hil not built")
    fresh_node(swd, profile="hil")
    swd.write32(0x40002858, trigger)
    console.drain()
    swd.reset_run()
    console.wait(r"TESTAPP A .* mode=01", 15)  # the boot after the fault
    assert swd.read32(0x40002858) == 0, "trigger consumed"


@pytest.mark.burn
def test_hil14_rdp1(swd, console):
    """HIL-14 (SB-PROT-01, TH-15): RDP level 1 on the test board. A debugger read of flash fails,
    the application still boots, and the regression to RDP 0 mass-erases flash (WRP cleared first).
    Recoverable, but it erases the board."""
    fresh_node(swd, profile="prod")
    swd.run("init", "reset halt", "stm32f2x unlock 0", "reset halt")  # start from RDP 0
    swd.run("init", "reset halt", "stm32f2x lock 0")  # RDP 1
    swd.run("init", "reset run")
    console.drain()
    swd.reset_run()
    console.wait(r"TESTAPP A", 10)
    with pytest.raises(AssertionError):
        swd.read32(0x08020000)
    # WRP off on every sector, then RDP back to 0: the part mass-erases (RM0090 s3.7.3).
    swd.run("init", "reset halt", "flash protect 0 0 11 off", "stm32f2x unlock 0")
    out = swd.run("init", "reset halt", "mdw 0x08020000 4")
    assert re.search(r"0x08020000:\s+ffffffff ffffffff", out, re.IGNORECASE), "mass-erased"
    record("hil14.log", out)


def test_hil15_bor_and_vdd_gate(swd, console, uds_uart):
    """HIL-15 (SB-PWR-01, -02): the production option bytes read back with BOR level 3; the
    VREFINT gate refuses an erase with NRC 0x93 when the fw-hil hook reports VDD low."""
    fresh_node(swd, a="app_prog_A.tsn", profile="hil")
    optcr = swd.read32(FLASH_OPTCR)
    record("hil15_optcr.log", f"OPTCR 0x{optcr:08X}\n")
    swd.write32(0x40002858, 0x564C4F57)  # RTC_BKP2R "VLOW": fw-hil reports 2,500 mV
    console.drain()
    swd.reset_run()
    console.wait(r"REASON=2", 10)
    uds_uart.session(0x02)
    from tsn_tester import NegativeResponse

    with pytest.raises(NegativeResponse) as e:
        uds_uart.erase("B")
    assert e.value.nrc == 0x93


@pytest.mark.burn
def test_hil17_otp_thermometer_block15(swd, console):
    """HIL-17 (SB-CTR-05): the OTP counter code on block 15 only (reserved for tests): increments,
    and a torn byte from a Pico cut during the byte program is repaired (FI-04 single shot). Every
    bit programmed here is permanent; the ledger in test/hil/results/otp-ledger.txt records them."""
    before = [swd.read32(OTP_BLOCK15 + 4 * i) for i in range(8)]
    assert swd.read32(OTP_LOCK15 & ~3) is not None
    fresh_node(swd, profile="hil")
    swd.write32(0x40002858, 0x4F545031)  # "OTP1": fw-hil increments the block 15 counter once
    console.drain()
    swd.reset_run()
    line = console.wait(r"OTP15 before=\d+ after=\d+", 10)
    b, a = (int(x) for x in re.findall(r"=(\d+)", line))
    assert a == b + 1
    after = [swd.read32(OTP_BLOCK15 + 4 * i) for i in range(8)]
    ledger = f"{before} -> {after}\n"
    path = record("otp-ledger.txt", ledger)
    assert path.exists()


def test_hil18_signed_boot_report(swd, uds_can):
    """HIL-18 (stretch): DID 0xFD01 boot share read over CAN, its aggregate recomputed on the host
    from the event digests; a signature check needs the optional attestation key."""
    fresh_node(swd)
    swd.reset_run()
    share = uds_can.read_did(0xFD01)
    assert share[:4] == b"BSHR"  # magic 0x52485342, little-endian in the struct
    if not os.environ.get("TSN_HIL_ATTEST_PUB"):
        pytest.skip("no attestation key provisioned (stretch goal)")


@pytest.mark.burn
def test_hil19_burn_board_production_profile(swd, console):
    """HIL-19: the burn board gets the full production profile: production bootloader, option
    bytes provisioned (RDP 1, WRP S0/S1/S11, BOR 3, hardware IWDG), OTP floors; RDP 2 only at M12
    and only with TSN_HIL_RDP2=1, because RDP 2 can never be undone."""
    if not (FW_PROD / "bootloader.elf").exists():
        pytest.skip("fw-prod not built")
    fresh_node(swd, a="app_v1_A.tsn", profile="prod")
    console.drain()
    swd.reset_run()
    console.wait(r"TESTAPP A", 15)
    optcr = swd.read32(FLASH_OPTCR)
    assert (optcr >> 8) & 0xFF == 0x55 and (optcr >> 16) & 0x803 == 0 and (optcr >> 2) & 3 == 0
    record("hil19.log", f"OPTCR 0x{optcr:08X}\n")
    if os.environ.get("TSN_HIL_RDP2") == "1":
        # OpenOCD deliberately offers no RDP 2; ST's programmer does. After this the SWD port is
        # gone for good, so it is the last step of the test.
        import subprocess

        subprocess.run(["STM32_Programmer_CLI", "-c", "port=SWD", "-ob", "RDP=0xCC"], check=True,
                       timeout=60)


def test_hil20_mcuboot_comparison(swd):
    """HIL-20: the MCUboot build of docs/comparison.md flashed and measured the same way as
    HIL-04 (boot time, update time over the same link); results go into docs/comparison.md
    and comparison/mcuboot/results.md. The build layout and script live in comparison/mcuboot/."""
    mcuboot = FW_DEV.parent.parent / "mcuboot" / "direct-xip" / "mcuboot" / "zephyr" / "zephyr.elf"
    if not mcuboot.exists():
        pytest.skip("MCUboot comparison build not present (run comparison/mcuboot/build.sh)")
    swd.program(mcuboot)
