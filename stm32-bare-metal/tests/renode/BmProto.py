# SPDX-License-Identifier: Apache-2.0
"""Robot Framework keyword library: the framed protocol over Renode's UART.

Renode exposes USART2 as a server socket terminal; this library connects to
it with bmtool's Client, the same client the HIL suite uses on the bench.
"""
import os
import socket
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools", "bmtool"))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from bmtool import crash as crashmod  # noqa: E402
from bmtool import logdec  # noqa: E402
from bmtool.protocol import ERR, FI, LOG, OK, TR, Client  # noqa: E402


class BmProto:
    ROBOT_LIBRARY_SCOPE = "SUITE"

    def __init__(self):
        self.cl = None

    def connect_proto(self, port, timeout=10):
        port = int(port)
        deadline = time.monotonic() + float(timeout)
        last = None
        while time.monotonic() < deadline:
            try:
                s = socket.create_connection(("127.0.0.1", port), timeout=1)
                s.close()
                break
            except OSError as e:
                last = e
                time.sleep(0.2)
        else:
            raise AssertionError(f"cannot connect to Renode terminal on {port}: {last}")
        self.cl = Client(f"socket://127.0.0.1:{port}", timeout=1.0, retries=3)

    def disconnect_proto(self):
        if self.cl is not None:
            self.cl.close()
            self.cl = None

    def wait_for_console_text(self, needle, timeout=10):
        t = self.cl.wait_text(needle, float(timeout))
        if t is None:
            raise AssertionError(f"'{needle}' not seen on the console; got {self.cl.text[-5:]}")
        return t

    def clear_console_text(self):
        self.cl.text.clear()

    def proto_ping_should_succeed(self, payload="robot"):
        if not self.cl.ping(payload.encode()):
            raise AssertionError("PING failed")

    def proto_request(self, ftype, body_hex="", timeout=1.0):
        st, body = self.cl.request(int(ftype, 0) if isinstance(ftype, str) else int(ftype), bytes.fromhex(body_hex),
                                   timeout=float(timeout))
        return [ERR.get(st, str(st)), body.hex()]

    def proto_send(self, ftype, body_hex=""):
        """Send a request and return its sequence number without waiting, so the
        test can act on the machine (drive a pin) while the target is busy."""
        from bmtool import framing

        ft = int(ftype, 0) if isinstance(ftype, str) else int(ftype)
        self.cl.seq = (self.cl.seq % 255) + 1
        self.cl.send_raw(framing.build(ft, self.cl.seq, 0, bytes.fromhex(body_hex)))
        return self.cl.seq

    def proto_wait_response(self, ftype, seq, timeout=5.0):
        """Wait for the response to a request sent with Proto Send."""
        import queue

        ft = int(ftype, 0) if isinstance(ftype, str) else int(ftype)
        deadline = time.monotonic() + float(timeout)
        while time.monotonic() < deadline:
            try:
                f = self.cl.responses.get(timeout=max(0.001, deadline - time.monotonic()))
            except queue.Empty:
                break
            if f.seq == int(seq) and f.type == ft:
                return [ERR.get(f.status, str(f.status)), f.body[1:].hex()]
        raise AssertionError(f"no response to type 0x{ft:02x} seq {seq} within {timeout} s")

    def get_info(self):
        return self.cl.info()

    def get_stats(self):
        st, blocks = self.cl.stats()
        if st != OK:
            raise AssertionError(f"STATS status {ERR.get(st, st)}")
        return blocks

    def run_on_target_test(self, name, args_hex="", timeout=2.0, expect="OK"):
        st, body = self.cl.test_run(name, bytes.fromhex(args_hex), timeout=float(timeout))
        if expect and ERR.get(st, str(st)) != expect:
            raise AssertionError(f"TEST_RUN {name}: status {ERR.get(st, st)}, body {body.hex()}")
        return body.hex()

    def inject_fault(self, kind):
        st, _ = self.cl.fault(kind)
        if st != OK:
            raise AssertionError(f"FAULT_INJECT {kind}: {ERR.get(st, st)}")

    def get_crash_record(self, slot=0xFF):
        st, data = self.cl.get_crash(int(str(slot), 0))
        if data is None:
            raise AssertionError(f"GET_CRASH {slot}: {ERR.get(st, st)}")
        return crashmod.parse(data)

    def crash_record_should_be(self, rec, reason, *bits):
        if not rec["valid"]:
            raise AssertionError(f"record invalid: {rec}")
        if rec["reason_name"] != reason:
            raise AssertionError(f"reason {rec['reason_name']}, expected {reason}; cfsr {rec['cfsr_names']}")
        for b in bits:
            if b not in rec["cfsr_names"] + rec["hfsr_names"] + rec["flag_names"]:
                raise AssertionError(f"{b} not in {rec['cfsr_names'] + rec['hfsr_names'] + rec['flag_names']}")

    def decode_crash_record(self, rec_slot, elf):
        st, data = self.cl.get_crash(int(str(rec_slot), 0))
        rec = crashmod.parse(data)
        if crashmod.elf_build_id(elf) != rec["build_id"]:
            raise AssertionError("build ID of record and ELF differ")
        return crashmod.format_record(rec, elf)

    def collect_log_lines(self, elf, seconds=1.0):
        info = self.cl.info()
        dec = logdec.Decoder(elf, info["build_id"])
        if not dec.match:
            raise AssertionError("ELF build ID does not match the device")
        lines = []
        end = time.monotonic() + float(seconds)
        while time.monotonic() < end:
            try:
                fr = self.cl.unsolicited.get(timeout=0.05)
            except Exception:
                continue
            if fr.type == LOG:
                lines.append(dec.decode(fr.body))
        return lines

    def send_bytes_and_expect_echo(self, size, chunk=200):
        """PING with random payloads: RN-UART-01 style RX path stress."""
        import random

        rng = random.Random(1234)
        sent = 0
        while sent < int(size):
            n = min(int(chunk), int(size) - sent)
            payload = bytes(rng.getrandbits(8) for _ in range(n))
            st, body = self.cl.request(1, payload, timeout=2.0)
            if st != OK or body != payload:
                raise AssertionError(f"echo mismatch at offset {sent}")
            sent += n
        return sent

    def burst_frames_should_be_complete(self, total, timeout=10):
        """Collect BURST frames (type 0x23) and check order and content."""
        total = int(total)
        got = 0
        expect_idx = 0
        deadline = time.monotonic() + float(timeout)
        while got < total and time.monotonic() < deadline:
            try:
                fr = self.cl.unsolicited.get(timeout=0.2)
            except Exception:
                continue
            if fr.type != 0x23:
                continue
            idx = int.from_bytes(fr.body[:2], "little")
            if idx != expect_idx:
                raise AssertionError(f"burst frame {idx}, expected {expect_idx}")
            data = fr.body[2:]
            want = bytes((got + k) & 0xFF for k in range(len(data)))
            if data != want:
                raise AssertionError(f"burst frame {idx} content differs")
            got += len(data)
            expect_idx += 1
        if got != total:
            raise AssertionError(f"received {got} of {total} burst bytes")

    def can_exchange(self, other, total, can_id, chunk=20, gap_us=300):
        """Send total frames from this node in chunks (TEST_RUN can_send_many)
        and collect them on the other node with CAN_EVENT, checking that every
        frame arrives once and in order. Returns the number received."""
        import struct

        total = int(total)
        can_id = int(can_id, 0) if isinstance(can_id, str) else int(can_id)
        got = 0
        sent = 0
        while sent < total:
            n = min(int(chunk), total - sent)
            st, body = self.cl.test_run("can_send_many", struct.pack("<IHH", can_id, n, int(gap_us)), timeout=10.0)
            if st != OK:
                raise AssertionError(f"can_send_many status {ERR.get(st, st)}")
            seen = 0
            deadline = time.monotonic() + 15.0
            while seen < n and time.monotonic() < deadline:
                st, ev = other.cl.request(0x15, b"", timeout=5.0)
                for k in range(0, len(ev), 15):
                    fid, _flags, dlc, _fmi = struct.unpack_from("<IBBB", ev, k)
                    counter = struct.unpack_from("<I", ev, k + 7)[0]
                    if fid != can_id or dlc != 4:
                        continue
                    if counter != seen:
                        raise AssertionError(f"frame {sent + seen}: counter {counter}, expected {seen}")
                    seen += 1
                if not ev:
                    time.sleep(0.05)
            got += seen
            sent += n
            if seen != n:
                break
        return got

    def device_should_have_reset(self, timeout=5):
        t = self.cl.wait_text("stm32-bare-metal", float(timeout))
        if t is None:
            raise AssertionError("no boot banner after the fault")
        return t

    def fi_kinds(self):
        return sorted(FI)

    def tr_names(self):
        return sorted(TR)
