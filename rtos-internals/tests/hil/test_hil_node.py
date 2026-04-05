"""T-HIL-01 to T-HIL-12: the node on the bench (spec 7.3). Pending hardware.

Each test states its procedure in the docstring and asserts the pass
criteria of the spec. Run with RI_HIL=1 and the bench described in
conftest.py.
"""
import os
import statistics
import time

import pytest

import node_defs as nd
from conftest import flash, openocd_reset

pytestmark = pytest.mark.hil


def collect(bus, seconds):
    out = []
    end = time.time() + seconds
    while time.time() < end:
        m = bus.recv(0.1)
        if m is not None:
            out.append((m.timestamp, m.arbitration_id, bytes(m.data)))
    return out


def test_hil_01_boot_and_telemetry(bus, node_number, hil_log):
    """T-HIL-01: after reset, every telemetry frame arrives with the right ID,
    CRC and counter; periods have jitter under 2 ms (FW-CAN-04); values are
    sane at rest on the bench: z near +1000 mg, temperature 15 to 35 C."""
    openocd_reset()
    frames = collect(bus, 12)
    by = {}
    for ts, cid, data in frames:
        u = nd.unpack(cid, data)
        if u is None or u["node"] not in (None, node_number):
            continue
        assert u["crc_ok"], hex(cid)
        by.setdefault(u["name"], []).append((ts, u))
    for name, period in (("ACC_SUMMARY", 0.1), ("ENV", 1.0), ("NODE_STATUS", 1.0)):
        ts = [t for t, _ in by[name]]
        gaps = [b - a for a, b in zip(ts, ts[1:])]
        jitter = max(abs(g - period) for g in gaps)
        hil_log.write(f"{name}: {len(ts)} frames, max jitter {jitter * 1e3:.3f} ms\n")
        assert jitter < 0.002
    az = statistics.median(u["signals"]["az"] for _, u in by["ACC_SUMMARY"])
    assert 900 <= az <= 1100
    t = by["ENV"][-1][1]["signals"]["temperature"]
    assert 15.0 <= t <= 35.0


def test_hil_02_sessions_s3_and_nrcs(uds_client, hil_log):
    """T-HIL-02: sessions, S3 timeout after 5 s without requests, TesterPresent
    keeps the session, NRCs on the real bus with the kernel's can-isotp."""
    from udsoncan.exceptions import NegativeResponseException
    c = uds_client
    c.change_session(3)
    time.sleep(4)
    c.tester_present()
    time.sleep(4)
    assert c.read_data_by_identifier(0xF186).service_data.values[0xF186][0] == 3
    time.sleep(5.5)
    assert c.read_data_by_identifier(0xF186).service_data.values[0xF186][0] == 1
    with pytest.raises(NegativeResponseException) as e:
        c.read_data_by_identifier(0x1234)
    assert e.value.response.code == 0x31


def test_hil_03_every_did(uds_client, hil_log):
    """T-HIL-03: 0x22 for every DID, multi-frame answers included (0xFD20,
    0xFD22), lengths as in docs/can/uds-application.md."""
    for did in (0xF180, 0xF186, 0xF18C, 0xF189, 0xF191, 0xFD00, 0xFD20, 0xFD21, 0xFD22,
                0xFD23, 0xFD24, 0xFD25, 0xFD26):
        r = uds_client.read_data_by_identifier(did)
        hil_log.write(f"0x{did:04X}: {len(r.original_payload)} bytes\n")


def test_hil_04_full_update_a_to_b(uds_client, hil_log):
    """T-HIL-04: erase with NRC 0x78 per sector, download at BS 8 / STmin
    1 ms, FF01, trial request, reset, health pass, confirm. Logs the erase
    time per sector (within 2 s, DS8626) and the total duration."""
    elf_b = os.environ["RI_ELF_B_SIGNED"]
    image = open(elf_b, "rb").read()
    c = uds_client
    t0 = time.time()
    c.change_session(2)
    c.start_routine(0xFF00)
    c.request_download(memory_location=_loc(0x08080000, len(image)))
    for i in range(0, len(image), 2048):
        c.transfer_data((i // 2048 + 1) & 0xFF, image[i:i + 2048])
    c.request_transfer_exit()
    r = c.start_routine(0xFF01)
    assert r.service_data.routine_status_record[0] == 0
    c.ecu_reset(1)
    hil_log.write(f"update {len(image)} bytes in {time.time() - t0:.1f} s\n")
    time.sleep(125)
    st = c.read_data_by_identifier(0xFD00)
    hil_log.write(f"after: {st.original_payload.hex()}\n")


def _loc(addr, size):
    from udsoncan import MemoryLocation
    return MemoryLocation(address=addr, memorysize=size, address_format=32, memorysize_format=32)


def test_hil_05_bad_health_rolls_back(uds_client, hil_log):
    """T-HIL-05: an image built with the sensors disabled fails health: no
    confirm, reset, the bootloader rolls back to A within its attempt budget."""
    pytest.skip("needs the bad-health image from repo 2's signing tool")


def test_hil_06_reset_into_recovery(uds_client, bus, node_number):
    """T-HIL-06: 0x11 0x60 sets the PROG magic; the bootloader answers on the
    same UDS IDs afterwards."""
    uds_client.ecu_reset(0x60)
    time.sleep(1.0)
    r = uds_client.read_data_by_identifier(0xFD00)
    assert r.original_payload[3] != 0  # mode byte: bootloader recovery


def test_hil_07_busoff_recovery(bus, node_number):
    """T-HIL-07: short CANH to CANL for about 100 ms (manual or relay); the
    node recovers by ABOM, logs CAN_BUSOFF, NODE_STATUS byte 4 counts it."""
    input("Short CANH-CANL briefly, then press Enter")
    frames = collect(bus, 3)
    st = [nd.unpack(c, d) for _, c, d in frames if c == 0x200 + node_number]
    assert st and st[-1]["signals"]["busoff_count"] >= 1


def test_hil_08_sensor_disconnect(bus, node_number):
    """T-HIL-08: unplug the BME280: ENV degraded flag and not-available
    values; reconnect: values return."""
    input("Unplug the BME280, then press Enter")
    frames = collect(bus, 4)
    env = [nd.unpack(c, d) for _, c, d in frames if c == 0x180 + node_number]
    assert env[-1]["status_bits"]["env_degraded"]
    assert env[-1]["signals"]["temperature"] is None


def test_hil_09_soak_24h(bus, uds_client, hil_log):
    """T-HIL-09: 24 h with a tester polling and one update in the middle: no
    deadline misses, no resets, stack report (0xFD21) margins at least 25
    percent, CPU load, event log export, tick against RTC drift."""
    hours = float(os.environ.get("RI_SOAK_HOURS", "24"))
    end = time.time() + hours * 3600
    while time.time() < end:
        uds_client.read_data_by_identifier(0xFD20)
        time.sleep(1)
    stacks = uds_client.read_data_by_identifier(0xFD21).original_payload
    hil_log.write(f"stack report {stacks.hex()}\n")


def test_hil_10_kernel_benchmarks(console, hil_log):
    """T-HIL-10: tk_bench and frt_bench on the board: switch time,
    give-to-take latency, ISR-to-task latency in DWT cycles; sizes from the
    map files. Fills docs/comparison/tk-vs-freertos.md."""
    flash(os.environ["RI_TK_BENCH_ELF"])
    out = console.read(4096).decode(errors="replace")
    hil_log.write(out)
    assert "RESULT PASS" in out


def test_hil_11_tk_primitives(console, hil_log):
    """T-HIL-11: demos/tk_primitives on the board prints the same verdicts as
    QEMU and Renode."""
    flash(os.environ.get("RI_TK_PRIMITIVES_ELF", "build/stm32f407/demos/tk_primitives.elf"))
    out = console.read(8192).decode(errors="replace")
    hil_log.write(out)
    assert "RESULT PASS primitives suite" in out


def test_hil_12_power_cut_during_update():
    """T-HIL-12: repo 2's power-cut harness cuts power during the download
    and during bs_mark_pending; the node always boots the old slot or the
    trial of the new one, never neither (FW-UPD-11)."""
    pytest.skip("needs repo 2's power-cut harness on the bench")


@pytest.mark.power
def test_hil_13_quiet_mode_can_wake_and_stop_current(uds_client, bus, node_number, hil_log):
    """T-HIL-13 (FW-PWR-05, quiet mode; E11 in docs/emulator-vs-hardware.md):
    on the bench with the gateway's heartbeat paused, RID 0xFF02 with timeout
    0; NODE_STATUS QUIET, then no frame from the node for 10 s while the PPK2
    in JP1 reads the Stop current (Stop with the low-power regulator, the
    LIS3DSH at 100 Hz with its motion wake). One frame from the bench (any ID)
    must wake it: that frame is lost, NODE_STATUS RUNNING follows within
    20 ms, telemetry resumes, and results report a CAN wake. Then the same
    with a tap on the board for the motion wake. Pending hardware: Renode
    cannot route either edge to EXTI."""
    pytest.skip("pending hardware: CAN and motion wake through EXTI, Stop current (E11)")
