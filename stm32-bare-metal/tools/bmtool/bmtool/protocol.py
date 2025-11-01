# SPDX-License-Identifier: Apache-2.0
"""Protocol constants and a request/response client (spec section 6.10).

The client works over any pyserial URL: a device path (/dev/ttyUSB0) for the
bench, or socket://localhost:PORT for Renode's server socket terminal.
"""
import queue
import struct
import threading
import time

from . import framing

# Frame types
PING = 0x01
GET_INFO = 0x02
RESET = 0x03
LOG = 0x04
GET_CRASH = 0x05
CLEAR_CRASH = 0x06
GPIO_SET = 0x10
GPIO_GET = 0x11
I2C_XFER = 0x12
SPI_XFER = 0x13
CAN_SEND = 0x14
CAN_EVENT = 0x15
ADC_READ = 0x16
FLASH_TEST = 0x17
PWM_SET = 0x18
IC_READ = 0x19
LOWPOWER = 0x1A
FAULT_INJECT = 0x20
TEST_RUN = 0x21
STATS = 0x22

# bm_err_t
ERR = {0: "OK", -1: "TIMEOUT", -2: "BUSY", -3: "NACK", -4: "BUS", -5: "ARLO", -6: "OVR", -7: "BADARG",
       -8: "BADADDR", -9: "HW", -10: "NOSPACE", -11: "CRC", -12: "STATE", -13: "RANGE", -14: "SCL_STUCK",
       -15: "UNSUPPORTED", -100: "FLASH_PGS", -101: "FLASH_PGP", -102: "FLASH_PGA", -103: "FLASH_WRP",
       -104: "FLASH_OP"}
OK = 0

# FAULT_INJECT kinds (apps/test_agent/fault_inject.h)
FI = {"null_read": 1, "unmapped_read": 2, "thumb_clear": 3, "unmapped_write": 4, "div_zero": 5,
      "unaligned": 6, "udf": 7, "nocp": 8, "fpu_context": 9, "assert_main": 10, "assert_isr": 11,
      "unhandled_irq": 12, "corrupt_msp": 13, "stack_overflow": 14, "exec_sram": 15, "null_struct": 16,
      "hang": 17}

# TEST_RUN ids: the BM_TR_ enums in apps/test_agent/test_cmds.h, periph_cmds.h
# and bench_cmds.h (name = enum name without BM_TR_, lower case). Ids 16, 17,
# 23 and 24 are not served: PWM, ADC, Stop and the stuck-bus fixture use the
# PWM_SET, ADC_READ, LOWPOWER and GPIO_SET frames. tests/host/check_tr_table.py
# keeps this table and the headers in step.
TR = {"dma_m2m": 1, "crc_hw": 2, "dma_circ": 3, "delay_us": 4, "dma_badaddr": 5, "time": 6, "gpio_lock": 7,
      "log_flood": 8, "exti_sw": 9, "log_replay": 10, "can_selftest": 11, "i2c_probe": 12, "spi_whoami": 13,
      "acc_sample": 14, "bme_measure": 15, "rtc": 18, "mpu_regions_ext": 19, "mpu_regions": 20,
      "iwdg": 21, "wwdg": 22, "can_send_many": 25, "button": 26, "uart_burst": 27, "lsi": 28, "can_rx_hook": 67,
      "boot_trace": 29, "mco1": 30, "gpio_toggle_stress": 31, "gpio_lock_probe": 32, "gpio_reconfig_leds": 33,
      "exti_loop_count": 34, "irq_latency": 35, "time_pulse": 36, "delay_pulse": 37, "dma_m2m_64k": 38,
      "dma_teif": 39, "uart_set_baud": 40, "uart_echo": 41, "uart_rx_latency": 42, "log_ring_tear": 43,
      "log_text_vs_token": 44, "log_swo": 45, "i2c_speed": 46, "i2c_soak": 47, "bme_stream": 48, "bme_cycles": 49,
      "can_bitrate": 50, "can_esr": 51, "can_reinit": 52, "ic_status": 53, "crc_busy": 54, "flash_inject": 55,
      "iwdg_timeout_trace": 56, "iwdg_reload_stop": 57, "sup_breadcrumb": 58, "rtc_lock_check": 59,
      "rtc_config": 60, "bkpsram_pattern": 61, "pwr_audit": 62, "run_hold": 63, "sleep_hold": 64, "stop_hold": 65,
      "fpu_latency": 66, "acc_fifo": 68}

RESET_CAUSES = ["UNKNOWN", "POR", "BOR", "IWDG", "WWDG", "LOWPOWER", "SOFTWARE", "PIN", "STANDBY_WAKE"]


class ProtocolError(Exception):
    pass


class Client:
    """Request/response over the framed protocol, with a reader thread.

    Unsolicited frames (LOG, EVENT) go to self.unsolicited; console text
    lines go to self.text.
    """

    def __init__(self, url, baud=115200, timeout=0.2, retries=3):
        import serial  # pyserial

        self.port = serial.serial_for_url(url, baudrate=baud, timeout=0.02)
        self.timeout = timeout
        self.retries = retries
        self.seq = 0
        self.reader = framing.FrameReader()
        self.responses = queue.Queue()
        self.unsolicited = queue.Queue()
        self.text = []
        self.raw_log = bytearray()
        self.corrupt_tx = None  # optional callable(bytes) -> bytes for noise tests
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def close(self):
        self._stop.set()
        self._thread.join(timeout=1)
        self.port.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def _run(self):
        while not self._stop.is_set():
            try:
                data = self.port.read(4096)
            except Exception:  # port closed under us
                return
            if not data:
                continue
            self.raw_log += data
            for f in self.reader.feed(data):
                if f.flags & framing.FLAG_RESPONSE:
                    self.responses.put(f)
                else:
                    self.unsolicited.put(f)
            while self.reader.text:
                self.text.append(self.reader.text.pop(0))

    def send_raw(self, data: bytes):
        if self.corrupt_tx:
            data = self.corrupt_tx(data)
        self.port.write(data)

    def request(self, ftype, body=b"", timeout=None, retries=None):
        """Send a request, return (status, payload). Retries on timeout."""
        timeout = self.timeout if timeout is None else timeout
        retries = self.retries if retries is None else retries
        for _ in range(retries + 1):
            self.seq = (self.seq % 255) + 1
            seq = self.seq
            self.send_raw(framing.build(ftype, seq, 0, body))
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                try:
                    f = self.responses.get(timeout=max(0.001, deadline - time.monotonic()))
                except queue.Empty:
                    break
                if f.seq == seq and f.type == ftype:
                    return f.status, f.body[1:]
        raise ProtocolError(f"no response to type 0x{ftype:02x} after {retries + 1} attempts")

    def wait_text(self, needle, timeout=2.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            for t in self.text:
                if needle in t:
                    return t
            time.sleep(0.01)
        return None

    # Convenience wrappers
    def ping(self, payload=b"bm"):
        st, body = self.request(PING, payload)
        return st == OK and body == payload

    def info(self):
        from .info import parse_info

        st, body = self.request(GET_INFO)
        if st != OK:
            raise ProtocolError(f"GET_INFO status {ERR.get(st, st)}")
        return parse_info(body)

    def stats(self):
        st, body = self.request(STATS)
        blocks = {}
        i = 0
        while i + 2 <= len(body):
            bid, ln = body[i], body[i + 1]
            blocks[bid] = list(struct.unpack(f"<{ln // 4}I", body[i + 2:i + 2 + ln]))
            i += 2 + ln
        return st, blocks

    def test_run(self, name, args=b"", timeout=1.0):
        return self.request(TEST_RUN, bytes([TR[name]]) + args, timeout=timeout)

    def fault(self, kind):
        return self.request(FAULT_INJECT, bytes([FI[kind]]))

    def get_crash(self, slot=0xFF):
        """Fetch a crash record (slot 0xFF = backup SRAM, n = ring, newest 0)."""
        data = bytearray()
        total = None
        part = 0
        while total is None or len(data) < total:
            st, body = self.request(GET_CRASH, bytes([slot, part]), timeout=0.5)
            if st != OK:
                return st, None
            total, off = struct.unpack("<HH", body[:4])
            data[off:off + len(body) - 4] = body[4:]
            part += 1
        return OK, bytes(data[:total])
