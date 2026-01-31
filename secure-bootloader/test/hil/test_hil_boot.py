# SPDX-License-Identifier: Apache-2.0
"""HIL-01, HIL-03, HIL-04, HIL-05, HIL-09, HIL-10, HIL-11: boot, handoff, timing and flash on
silicon. Each test starts from fresh_node(): bootloader, blank store and images written by SWD."""

from __future__ import annotations

import re

import pytest
from conftest import FW_DEV, FW_HIL, SLOT_B, fresh_node, record


def test_hil01_bring_up(swd, console):
    """HIL-01: the bootloader provisions a blank store, verifies slot A and boots it."""
    fresh_node(swd)
    console.drain()
    swd.reset_run()
    line = console.wait(r"TESTAPP A v1\.0\.0\+1 mode=01 slot=00 share=ok", 10)
    state = console.wait(r"STATE active=00 trial=ff A=a5 B=ff G=a5", 5)
    record("hil01.log", line + "\n" + state + "\n")


def test_hil03_handoff_state(swd, console):
    """HIL-03 (SB-HO-01 to -05): what the test image reads before it touches anything."""
    fresh_node(swd)
    console.drain()
    swd.reset_run()
    line = console.wait(r"TESTAPP A .* control=[0-9a-f]{2}", 10)
    fields = dict(re.findall(r"(\w+)=([0-9a-f]+)", line))
    assert fields["vtor"] == "08020200"  # vector table right after the 512-byte header
    assert fields["nvic"] == "00000000"  # every interrupt disabled at the jump
    assert fields["control"] == "00"  # privileged, MSP, no FPU context
    assert 0x10000000 < int(fields["msp"], 16) <= 0x10010000  # repo 1's stack top in CCM
    assert fields["events"] == "05"
    record("hil03.log", line + "\n")


def test_hil04_timing_and_size(swd, console):
    """HIL-04 (SB-PERF-01): DWT cycle counts reported by the fw-hil bootloader for SHA-256 per KB,
    the last image verification (hash, two Ed25519 checks) and the whole boot; the stack high-water
    mark from the painted stack. In Renode the same line reads, for comparison,
    "PERF sha_kb=120447 verify=7321637 boot=52317966 stack=3368" (instruction counts, no wait
    states)."""
    fresh_node(swd, profile="hil")
    console.drain()
    swd.reset_run()
    perf = console.wait(r"PERF sha_kb=\d+ verify=\d+ boot=\d+ stack=\d+", 10)
    v = {k: int(x) for k, x in re.findall(r"(\w+)=(\d+)", perf)}
    hz = 168_000_000
    assert v["boot"] / hz < 0.400, "reset to jump under 400 ms (LA-01 cross-checks)"
    assert v["stack"] < 6 * 1024
    record("hil04.log", perf + f"\nboot_ms={v['boot'] * 1000 / hz:.1f}\n")


@pytest.mark.la
def test_hil05_flash_timing(swd, console, uds_can):
    """HIL-05 (SB-FLASH-02): erase and program times on silicon, measured on the analyser as the
    TP_FLASHOP high intervals (high from just before STRT or the first word until BSY clears) while
    tsn-tester erases slot B (three 128 KB sectors) and downloads a 14.6 KB image in 1,024-byte
    blocks. The boot itself also erases S2 (16 KB) on a blank store."""
    import threading
    import time

    from la import capture

    fresh_node(swd, a="app_prog_A.tsn")
    console.drain()
    swd.reset_run()
    console.wait(r"REASON=2", 10)
    image = (FW_DEV / "app_v2_B.tsn").read_bytes()
    threading.Thread(target=lambda: (time.sleep(0.5), uds_can.update("B", image, reset=False)),
                     daemon=True).start()
    cap = capture(["TP_FLASHOP"], 15.0, rate=1_000_000, trigger="TP_FLASHOP=r")
    ops = [(b - a) for a, b in cap.high_intervals("TP_FLASHOP") if b != float("inf")]
    erases = sorted(ops, reverse=True)[:3]
    programs = [d for d in ops if d < 0.1]
    # DS8626: a 128 KB sector erase at x32 takes about 1 s typical, 2 s maximum.
    assert len(erases) == 3 and all(0.2 < e <= 2.0 for e in erases), erases
    record("hil05.log", f"128 KB erases (s): {[round(e, 3) for e in erases]}\n"
                        f"program calls: {len(programs)}, longest {max(programs) * 1000:.2f} ms\n")


def test_hil09_lower_counter_refused(swd, uds_can):
    """HIL-09 (SB-CTR-02): an image with a counter below the floor is refused at 0xFF01 and the
    node keeps booting its current image."""
    fresh_node(swd, a="app_v2_A.tsn")  # counter 6 committed at provisioning
    swd.reset_run()
    reason = uds_can.update("B", (FW_DEV / "app_old_B.tsn").read_bytes(), reset=False)
    assert reason == 0x09  # COUNTER_LOW
    st = uds_can.boot_state()
    assert st.state[1] != "PENDING"


def test_hil10_hanging_trial_rolls_back(swd, console, uds_can):
    """HIL-10 (SB-BOOT-05): the real IWDG resets a trial that never kicks it, three times, then
    the bootloader rolls back (LA-06 records the timeline)."""
    fresh_node(swd, a="app_prog_A.tsn")  # requests recovery on its first run
    console.drain()
    swd.reset_run()
    console.wait(r"MODE=1 REASON=2", 10)
    reason = uds_can.update("B", (FW_DEV / "app_hang_B.tsn").read_bytes(), reset=True)
    assert reason == 0
    for _ in range(3):
        console.wait(r"TESTAPP B v1\.2\.0\+3 mode=02 slot=01", 15)
        console.wait(r"HANG", 2)
    line = console.wait(r"TESTAPP A .* mode=03 slot=00 .* rbreason=14", 15)
    record("hil10.log", line + "\n")


@pytest.mark.la
@pytest.mark.pico
def test_hil11_hardware_watchdog_reconfigured_in_time(swd):
    """HIL-11 (SB-WDG-02): with WDG_SW = 0 the IWDG runs from reset at its fastest default
    timeout; the bootloader must reach its IWDG reconfiguration in under 50 ms. The DWT is not
    running that early, so this is measured from power-on: the Pico switches the board on (its
    gate on the analyser's AUX channel) and TP_STAGE's first edge follows the reload write
    (hal_init_early)."""
    from la import capture
    from pico import Pico

    p = Pico.open()
    fresh_node(swd)
    p.power(False)
    import threading
    import time

    threading.Thread(target=lambda: (time.sleep(0.5), p.power(True)), daemon=True).start()
    cap = capture(["AUX", "TP_STAGE"], 2.0, trigger="AUX=r")
    on = cap.edges("AUX")[0]
    stage = [t for t in cap.edges("TP_STAGE") + cap.edges("TP_STAGE", rising=False) if t > on]
    assert stage, "no TP_STAGE edge after power-on"
    dt = min(stage) - on
    assert dt < 0.050
    record("hil11.log", f"power-on to IWDG reconfiguration (TP_STAGE edge 1): {dt * 1000:.2f} ms\n")


def test_hil_fw_hil_images_exist():
    """The fw-hil build (TSN_HIL_HOOKS=ON) provides the PERF report and the bench triggers."""
    if not (FW_HIL / "bootloader.elf").exists():
        pytest.skip("fw-hil not built")
    assert SLOT_B == 0x08080000
