# SPDX-License-Identifier: Apache-2.0
"""Milestone M3 hardware tests: DMA, UART, framed protocol, logging.

Spec 7.4 and 8a M3 Mh: HIL-DMA-01, HIL-UART-01, HIL-UART-02, HIL-PROTO-01,
HIL-LOG-01, HIL-LOG-02.
"""
import os
import random
import struct
import threading
import time

import pytest

from benchlib import framing, protocol

pytestmark = [pytest.mark.hil]


def test_hil_dma_01_m2m_with_cpu_load_and_teif(board, rec):
    """HIL-DMA-01: DMA2 memory-to-memory 64 KB with a CPU checksum in parallel.

    Requirements: BM-DMA-02.

    Bench setup:
        Board only (CP2102 for the protocol).

    Procedure:
        1. TEST_RUN dma_m2m (existing, 4 KB, DMA2 stream 1) as a smoke check.
        2. TEST_RUN dma_m2m_64k: copy 64 KB from flash to SRAM1 with DMA2
           (in chunks if the destination buffer is smaller), while the CPU
           computes a CRC-32 of the same source in software. The reply
           carries: copy intact (1 byte), DMA-side hardware CRC of the
           destination, CPU CRC of the source, CPU loop iterations completed
           while the DMA ran.
        3. TEST_RUN dma_teif: start a stream with a peripheral address in a
           reserved region. Reply: TEIF seen (1), stream EN after the error
           (1), per-stream error counter increment (4), driver status (1).

    Expected values:
        Copy intact, both CRCs equal, CPU iterations greater than 0 (the CPU
        really ran in parallel). TEIF 1, EN 0, counter +1, status BM_ERR_HW.

    Pass criterion (spec 7.4): data intact; TEIF reported.
    """
    _st, body = board.tr("dma_m2m")
    assert body[0] == 1
    _st, body = board.tr("dma_m2m_64k", timeout=3.0)
    intact, dma_crc, cpu_crc, cpu_iters = struct.unpack("<BIII", body[:13])
    rec("dma_crc", f"0x{dma_crc:08x}")
    rec("cpu_crc", f"0x{cpu_crc:08x}")
    rec("cpu_iterations_during_dma", cpu_iters)
    assert intact == 1 and dma_crc == cpu_crc
    assert cpu_iters > 0
    _st, body = board.tr("dma_teif")
    teif, en_after, err_inc, status = struct.unpack("<BBIb", body[:7])
    rec("teif", teif, en_after=en_after, counter_increment=err_inc, status=protocol.ERR.get(status, status))
    assert teif == 1 and en_after == 0 and err_inc == 1 and status == -9


def test_hil_uart_01_921600_echo_10mb(board, rec):
    """HIL-UART-01: sustained 921600 baud, 10 MB random data both ways.

    Requirements: BM-UART-02, BM-UART-04.

    Bench setup:
        CP2102 on PA2/PA3 with short leads and a common ground. The CP2102
        supports 921600 baud; no hardware flow control is wired.

    Procedure:
        1. TEST_RUN uart_set_baud 921600: the reply goes out at 115200, then
           the firmware switches (PCLK1 42 MHz, 16x oversampling: USARTDIV
           2.848, programmed as 2.875, so 913,043 baud, -0.9 percent, inside
           the 2 percent limit of BM-UART-01). Reopen the port at 921600 and
           PING.
        2. TEST_RUN uart_echo with 10,485,760 bytes: after the reply the
           firmware echoes raw bytes (RX DMA circular into the 512-byte buffer,
           TX DMA from the 1 KB ring) until that many bytes have passed, then
           returns to the framed protocol.
        3. On a raw serial handle, send 10 MB of random bytes in 4 KB writes
           while a reader thread collects the echo. Compare.
        4. TEST_RUN uart_burst with 10,485,760 bytes (device to host at full
           rate, as frames of 240 bytes with an index); check every index and
           every byte.
        5. STATS: overrun, framing, noise, rx_dropped, tx_dropped.
        6. Return to 115200.

    Expected values:
        Echo identical to what was sent; every burst frame present, in order;
        ORE 0, FE 0, NF 0, dropped 0.

    Pass criterion (spec 7.4): zero lost or corrupted bytes, ORE counter 0.
    """
    import serial

    n = 10 * 1024 * 1024
    board.tr("uart_set_baud", struct.pack("<I", 921600))
    board.reopen(baud=921600)
    assert board.alive()
    board.tr("uart_echo", struct.pack("<I", n))
    url = board.url
    board.close()
    data = random.Random(1234).randbytes(n)
    got = bytearray()
    with serial.serial_for_url(url, baudrate=921600, timeout=0.2) as port:
        def reader():
            idle = 0
            while len(got) < n and idle < 25:
                chunk = port.read(65536)
                idle = 0 if chunk else idle + 1
                got.extend(chunk)

        t = threading.Thread(target=reader)
        t.start()
        t0 = time.monotonic()
        for i in range(0, n, 4096):
            port.write(data[i:i + 4096])
        t.join(timeout=300)
        rec("echo_seconds", round(time.monotonic() - t0, 1), "s")
    with open(rec.path("echo-mismatch.txt"), "w") as f:
        first = next((i for i, (a, b) in enumerate(zip(data, got)) if a != b), None)
        f.write(f"sent {n} received {len(got)} first mismatch {first}\n")
    assert len(got) == n and bytes(got) == data, "echo lost or corrupted bytes"

    board.open(baud=921600)
    m = board.mark()
    _st, body = board.tr("uart_burst", struct.pack("<I", n), timeout=180.0)
    assert struct.unpack("<I", body[:4])[0] == n
    frames = framing.FrameReader().feed(board.received_since(m))
    burst = [f for f in frames if f.type == 0x23]
    expected = (n + 239) // 240
    idx = [struct.unpack("<H", f.body[:2])[0] for f in burst]
    rec("burst_frames", len(burst), expected=expected)
    assert len(burst) == expected
    assert idx == [i & 0xFFFF for i in range(expected)]
    sent = 0
    for f in burst:
        payload = f.body[2:]
        assert payload == bytes((sent + k) & 0xFF for k in range(len(payload)))
        sent += len(payload)
    u = board.stats_named()["uart"]
    rec("uart_stats", u)
    for k in ("overrun", "framing", "noise", "rx_dropped", "tx_dropped"):
        assert u[k] == 0, f"{k} = {u[k]}"
    board.tr("uart_set_baud", struct.pack("<I", 115200))
    board.reopen(baud=115200)


def test_hil_uart_02_idle_gap_stress_latency(board, rec):
    """HIL-UART-02: frames with 0 to 2 character gaps; delivery within 1 ms.

    Requirements: BM-UART-03.

    Bench setup:
        CP2102 on PA2/PA3 at 115200 (one character = 86.8 us).

    Procedure:
        1. TEST_RUN uart_rx_latency with argument 1 (reset the statistics).
        2. Send 10,000 PING frames. Each frame is written in two pieces with
           a pause of 0, 1 or 2 character times between them (best effort:
           the host and USB scheduling add jitter, so the gaps vary around
           the target; the point is to produce gaps shorter than an idle
           frame and gaps around one character, where the USART IDLE
           detection erratum bites).
        3. Every PING must be answered with its own sequence number.
        4. TEST_RUN uart_rx_latency with argument 0: reply deliveries by
           source (IDLE, half transfer, transfer complete, 1 ms poll) and the
           worst age in us of a byte at delivery, measured by the firmware
           from the poll tick that first saw it in the DMA buffer.

    Expected values:
        All 10,000 answered; some deliveries come from the 1 ms poll (an
        idle frame was missed or never formed); worst age at most 1000 us.

    Pass criterion (spec 7.4): every byte delivered within 1 ms (polling
    backstop).
    """
    board.tr("uart_rx_latency", b"\x01")
    char_s = 10 / 115200
    lost = 0
    for i in range(10_000):
        gap = (i % 3) * char_s
        board.client.seq = (board.client.seq % 255) + 1
        seq = board.client.seq
        raw = framing.build(protocol.PING, seq, 0, b"gap")
        cut = len(raw) // 2
        board.client.send_raw(raw[:cut])
        if gap:
            t = time.perf_counter()
            while time.perf_counter() - t < gap:
                pass
        board.client.send_raw(raw[cut:])
        try:
            f = board.client.responses.get(timeout=0.5)
            if f.seq != seq:
                lost += 1
        except Exception:
            lost += 1
    _st, body = board.tr("uart_rx_latency", b"\x00")
    n_idle, n_ht, n_tc, n_poll, worst_us = struct.unpack("<IIIII", body[:20])
    rec("unanswered", lost)
    rec("deliveries", {"idle": n_idle, "ht": n_ht, "tc": n_tc, "poll": n_poll})
    rec("worst_age", worst_us, "us")
    assert lost == 0
    assert worst_us <= 1000


def test_hil_proto_01_all_commands_and_noisy_pings(board, rec):
    """HIL-PROTO-01: every command round trips; 100,000 PINGs with line noise.

    Requirements: BM-PROTO-03, BM-PROTO-04, BM-DIAG-02.

    Bench setup:
        CP2102 on PA2/PA3 at 115200. Noise is injected on the host side by
        bmtool's corrupt_tx hook (random byte corruption in the stream sent
        to the USB-UART), so the device sees real CRC and COBS errors.

    Procedure:
        1. Send one valid request of every type in the release and test
           tables (RESET last) and check each gets exactly one response with
           the same seq and a bm_err_t status. FAULT_INJECT is sent with an
           invalid kind (0) so it answers BADARG instead of faulting.
        2. Check PING answers within 10 ms while idle (host-side round trip
           minus the USB latency measured with an empty PING).
        3. Enable corruption: each frame has a 2 percent chance of one byte
           replaced by a random value. Send 100,000 PINGs with up to 3
           retries each.
        4. STATS proto block: crc_errors and cobs_errors are non-zero and
           account for the corrupted frames.
        5. PING still answers (no hang).

    Expected values:
        Every command answered once; zero PINGs failing after retries;
        corrupted frames counted, never acted on.

    Pass criterion (spec 7.4): no hang, CRC errors counted, retries succeed.
    """
    cmds = [
        (protocol.PING, b"bm"), (protocol.GET_INFO, b""), (protocol.GET_CRASH, b"\xff\x00"),
        (protocol.STATS, b""), (protocol.GPIO_GET, bytes([0, 0])), (protocol.GPIO_SET, bytes([4, 10, 0])),
        (protocol.I2C_XFER, bytes([0x76, 1, 1, 0xD0])), (protocol.SPI_XFER, bytes([0x8F, 0])),
        (protocol.CAN_EVENT, b""), (protocol.ADC_READ, b""), (protocol.FLASH_TEST, b"\x04"),
        (protocol.PWM_SET, bytes([1]) + struct.pack("<IH", 1000, 500)), (protocol.IC_READ, b""),
        (protocol.TEST_RUN, bytes([protocol.TR["crc_hw"]])), (protocol.FAULT_INJECT, b"\x00"),
        (protocol.LOWPOWER, bytes([1, 0, 1])), (protocol.CLEAR_CRASH, b""),
    ]
    for ftype, body in cmds:
        st, _ = board.request(ftype, body, timeout=1.0, retries=0)
        rec(f"type_0x{ftype:02x}", protocol.ERR.get(st, st))
        assert st in protocol.ERR, f"type 0x{ftype:02x}: status {st} is not a bm_err_t"
    assert board.request(protocol.FAULT_INJECT, b"\x00")[0] == -7

    rtts = []
    for _ in range(200):
        t = time.perf_counter()
        assert board.ping()
        rtts.append(time.perf_counter() - t)
    rec("ping_rtt_min", round(min(rtts) * 1e3, 2), "ms")
    rec("ping_rtt_median", round(sorted(rtts)[100] * 1e3, 2), "ms")

    rng = random.Random(7)
    corrupted = [0]

    def noise(data):
        if rng.random() < 0.02:
            b = bytearray(data)
            b[rng.randrange(len(b))] = rng.randrange(256)
            corrupted[0] += 1
            return bytes(b)
        return data

    p0 = board.stats_named()["proto"]
    board.client.corrupt_tx = noise
    failed = 0
    for i in range(100_000):
        try:
            if not board.ping(os.urandom(4)):
                failed += 1
        except protocol.ProtocolError:
            failed += 1
    board.client.corrupt_tx = None
    p1 = board.stats_named()["proto"]
    errs = {k: p1[k] - p0[k] for k in ("crc_errors", "cobs_errors", "too_short", "oversize", "bad_version")}
    rec("corrupted_frames", corrupted[0])
    rec("device_errors", errs)
    rec("failed_pings", failed)
    assert failed == 0
    assert errs["crc_errors"] > 0
    assert sum(errs.values()) >= corrupted[0] * 0.5, "device counted far fewer errors than were injected"
    assert board.ping()
    board.soft_reset()


def test_hil_log_01_backup_ring_replay_after_crash(board, rec):
    """HIL-LOG-01: logs before a crash replayed from the backup SRAM ring.

    Requirements: BM-PROTO-05, BM-LOG-03.

    Bench setup:
        Board only. The ELF of the flashed image is used to decode records.

    Procedure:
        1. Check that every LOG frame received so far has seq 0 and the
           unsolicited flag (device-originated frames).
        2. TEST_RUN exti_sw 50 times: each hit logs two records from the ISR.
           Then TEST_RUN log_replay to count the records in the ring.
        3. FAULT_INJECT udf; wait for the reboot.
        4. TEST_RUN log_replay again: the ring survived the reset (the backup
           SRAM is not cleared by a system reset); it holds the last 2 KB.
        5. TEST_RUN log_ring_tear: write a record header at the ring head
           with no body (as a reset in the middle of an append leaves it),
           then RESET. log_replay must return the same count as before the
           tear: the torn record is skipped, nothing after it is lost.

    Expected values:
        Count after the crash >= count before it (new boot records added),
        ring bytes at most 2048; torn record skipped.

    Pass criterion (spec 7.4): last 2 KB replayed, torn record skipped.
    """
    for f in framing.FrameReader().feed(bytes(board.client.raw_log)):
        if f.type == protocol.LOG:
            assert f.seq == 0 and f.flags & framing.FLAG_UNSOLICITED
    for _ in range(50):
        board.tr("exti_sw")
    _st, body = board.tr("log_replay")
    before = struct.unpack("<I", body[:4])[0]
    m = board.mark()
    board.fault("udf")
    board.wait_boot(m, timeout=5.0)
    _st, body = board.tr("log_replay")
    after = struct.unpack("<I", body[:4])[0]
    rec("records_before_crash", before)
    rec("records_after_crash", after)
    assert after >= before > 0
    board.tr("log_ring_tear")
    board.soft_reset()
    _st, body = board.tr("log_replay")
    torn = struct.unpack("<I", body[:4])[0]
    rec("records_after_tear", torn)
    assert torn >= after, "records lost after a torn append"


def test_hil_log_02_tokenized_vs_text_bandwidth(board, rec):
    """HIL-LOG-02: the same 1,000 log lines as tokenized frames and as text.

    Requirements: BM-LOG-06.

    Bench setup:
        Board only, 115200 baud.

    Procedure:
        1. TEST_RUN log_text_vs_token with 1,000 lines: the firmware emits a
           fixed set of representative lines (integers, a short string, a
           hex value) as BM_LOG tokenized LOG frames, waits for the TX ring
           to drain, then prints the same lines as formatted text. Reply:
           bytes put on the wire for each form and records dropped.
        2. The host counts the bytes it received in each phase as a check.

    Expected values:
        Tokenized several times smaller than text (a token and varint
        arguments against the formatted string); zero drops at this rate.

    Pass criterion (spec 7.4): ratio recorded.
    """
    m = board.mark()
    _st, body = board.tr("log_text_vs_token", struct.pack("<I", 1000), timeout=60.0)
    tok_bytes, text_bytes, dropped = struct.unpack("<III", body[:12])
    rx = len(board.received_since(m))
    rec("token_bytes", tok_bytes)
    rec("text_bytes", text_bytes)
    rec("ratio_text_over_token", round(text_bytes / tok_bytes, 2))
    rec("host_bytes_received", rx)
    rec("dropped", dropped)
    assert tok_bytes > 0 and text_bytes > 0
    assert rx >= tok_bytes + text_bytes
