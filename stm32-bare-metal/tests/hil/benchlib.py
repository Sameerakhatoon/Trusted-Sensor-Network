# SPDX-License-Identifier: Apache-2.0
"""Bench helpers for the hardware-in-the-loop suite (spec section 7.4).

The fixtures in conftest.py build these objects; the test files use them
directly. Nothing here talks to hardware at import time, so collection works
on a machine with no board, no analyzer and no pyserial.
"""
import datetime
import json
import os
import pathlib
import re
import socket
import struct
import subprocess
import sys
import time

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[2]
for _p in (ROOT / "tools" / "bmtool", ROOT / "tools"):
    if str(_p) not in sys.path:
        sys.path.insert(0, str(_p))

from bmtool import crash as bm_crash  # noqa: E402
from bmtool import framing, protocol  # noqa: E402

SKIP_REASON = "pending hardware"
README = "tests/hil/README.md"

# STATS block layouts (apps/common/bm_core_cmds.c, apps/test_agent/periph_cmds.c).
STATS_FIELDS = {
    1: ("uart", ["rx_bytes", "tx_bytes", "overrun", "framing", "noise", "parity", "rx_dropped", "tx_dropped",
                 "idle_events", "dma_errors", "rx_circular"]),
    2: ("proto", ["frames_ok", "crc_errors", "cobs_errors", "oversize", "bad_version", "too_short",
                  "unknown_type", "rx_overflow", "tx_dropped", "responses"]),
    3: ("log", ["emitted", "dropped", "filtered", "ring_records"]),
    4: ("diag", ["cause", "raw_csr", "boot_count", "crash_count", "iwdg_resets", "wwdg_resets", "css_events"]),
    5: ("i2c", ["transfers", "nacks", "timeouts", "berr", "arlo", "swrst_recoveries", "bus_clears",
                "rcc_resets", "give_ups", "faulted"]),
    6: ("can", ["tx_frames", "rx_fifo0", "rx_fifo1", "tx_errors", "arb_lost", "fifo_overruns", "rx_dropped",
                "to_bus_off", "recoveries", "tec", "rec", "state"]),
    7: ("spi", ["transfers", "dma_transfers", "overruns", "mode_faults", "timeouts", "acc_samples",
                "acc_drdy_stalls", "acc_who_am_i"]),
}
CAN_STATES = ["ERROR_ACTIVE", "ERROR_WARNING", "ERROR_PASSIVE", "BUS_OFF"]

# Wake source bits (drivers/pwr/bm_pwr.h) and software reset reasons
# (bsp/core/bm_bkp_map.h).
WAKE_RTC, WAKE_ACC, WAKE_UART, WAKE_WKUP_PIN, WAKE_ALARM, WAKE_CAN = 1, 2, 4, 8, 16, 32
SW_REASONS = {0: "NONE", 1: "CRASH", 2: "ASSERT", 3: "HOST", 4: "MAIN_RETURNED", 5: "WDG_EARLY", 6: "CLOCK"}

# GPIO port numbers (bsp/board/bm_pins.h).
PORT = {c: i for i, c in enumerate("ABCDEFGHI")}

# DS8626 values used as pass limits (docs/hw/ds8626-values.md).
DS = {
    "lsi_min_hz": 17000, "lsi_max_hz": 47000,
    "erase_128k_max_s": 2.0, "word_program_max_us": 100.0,
    "run_168_all_on_ma": 87.0, "run_168_all_off_ma": 40.0,
    "sleep_168_on_ma": 59.0, "sleep_168_off_ma": 12.0,
    "stop_mr_flash_stop_ma": 0.45, "stop_mr_flash_pd_ma": 0.40,
    "stop_lp_flash_stop_ma": 0.31, "stop_lp_flash_pd_ma": 0.28,
    "standby_bkp_on_rtc_on_ua": 4.0, "standby_bkp_off_rtc_on_ua": 3.3,
    "standby_bkp_on_rtc_off_ua": 3.0, "standby_bkp_off_rtc_off_ua": 2.2,
}


def env(name, default=None):
    v = os.environ.get(name)
    return default if v in (None, "") else v


def hil_enabled():
    return os.environ.get("BM_HIL") == "1"


def git_describe():
    try:
        out = subprocess.run(["git", "-C", str(ROOT), "describe", "--always", "--dirty", "--tags"],
                             capture_output=True, text=True, check=False, timeout=10).stdout.strip()
        return out or "nogit"
    except (OSError, subprocess.SubprocessError):
        return "nogit"


def default_logdir():
    stamp = datetime.date.today().isoformat()
    return ROOT / "tests" / "hil" / "logs" / f"{stamp}-{git_describe()}"


def elf_path(var, default_rel):
    return pathlib.Path(env(var, str(ROOT / default_rel)))


IMAGES = {
    "debug": ("BM_ELF", "build/fw-debug/apps/test_agent.elf"),
    "release": ("BM_ELF_RELEASE", "build/fw-release/apps/test_agent.elf"),
    "tim2": ("BM_ELF_TIM2", "build/fw-tim2/apps/test_agent.elf"),
    "nodebug": ("BM_ELF_NODEBUG", "build/fw-nodebug/apps/test_agent.elf"),
    "spi_slow": ("BM_ELF_SPI_SLOW", "build/fw-spi-slow/apps/test_agent.elf"),
    "main_return": ("BM_ELF_MAIN_RETURN", "build/fw-debug/apps/main_return.elf"),
}


def image(name):
    var, rel = IMAGES[name]
    p = elf_path(var, rel)
    if not p.exists():
        pytest.skip(f"image '{name}' not built: set {var} or build {rel}")
    return p


# ---------------------------------------------------------------------------
# Recording: measurements, notes and per-test files


class Recorder:
    """Writes measurements to <logdir>/measurements.csv and the JUnit XML."""

    def __init__(self, logdir, test_id, user_properties=None):
        self.logdir = pathlib.Path(logdir)
        self.test_id = test_id
        self.dir = self.logdir / re.sub(r"[^A-Za-z0-9_.-]+", "_", test_id)
        self.dir.mkdir(parents=True, exist_ok=True)
        self._props = user_properties
        self.values = {}

    def __call__(self, name, value, unit="", **ctx):
        self.values[name] = value
        if self._props is not None:
            self._props.append((name, f"{value} {unit}".strip()))
        row = {"time": datetime.datetime.now().isoformat(timespec="seconds"), "test": self.test_id,
               "name": name, "value": value, "unit": unit, **ctx}
        with open(self.logdir / "measurements.csv", "a", encoding="utf-8") as f:
            f.write(json.dumps(row) + "\n")
        return value

    def note(self, text):
        with open(self.dir / "notes.txt", "a", encoding="utf-8") as f:
            f.write(text.rstrip() + "\n")

    def path(self, name):
        return self.dir / name


# ---------------------------------------------------------------------------
# Operator prompts and the meter


class Operator:
    """Manual steps. Prompts go to the real terminal even under capture."""

    def __init__(self, config, rec=None):
        self._capman = config.pluginmanager.getplugin("capturemanager")
        self.rec = rec
        self.auto = env("BM_OPERATOR_AUTO") == "1"

    def _input(self, prompt):
        if self.auto:
            pytest.skip("manual step needs an operator (BM_OPERATOR_AUTO=1)")
        with self._capman.global_and_fixture_disabled():
            return input(prompt)

    def do(self, text):
        """Ask the operator to perform an action and press Enter."""
        self._input(f"\n[OPERATOR] {text}\n  Press Enter when done (or type 'skip'): ")
        if self.rec:
            self.rec.note(f"operator: {text}")

    def confirm(self, question):
        """Yes/no question; returns True for yes."""
        ans = self._input(f"\n[OPERATOR] {question} [y/n]: ").strip().lower()
        if self.rec:
            self.rec.note(f"operator: {question} -> {ans}")
        return ans.startswith("y")

    def ask(self, question):
        ans = self._input(f"\n[OPERATOR] {question}: ").strip()
        if self.rec:
            self.rec.note(f"operator: {question} -> {ans}")
        return ans

    def power_cycle(self, why="clear DHCSR.C_DEBUGEN and the watchdogs"):
        self.do(f"Power-cycle the board: unplug the ST-LINK USB cable, wait 2 s, plug it back ({why}).")


class Meter:
    """Manual meter readings, recorded with method, range and temperature."""

    def __init__(self, operator, rec):
        self.op = operator
        self.rec = rec

    def read(self, name, unit, setup, meter_range=None, method=None, record=True):
        """Prompt for one reading; returns it as a float in `unit`."""
        while True:
            txt = self.op.ask(f"{setup}\n  Enter the {name} reading in {unit}")
            try:
                value = float(txt)
                break
            except ValueError:
                print(f"  '{txt}' is not a number, try again")
        rng = meter_range or self.op.ask("Meter range used (for example 'uA 400', 'mA 40')")
        meth = method or env("BM_METER_METHOD", "DMM in series with JP1 (IDD)")
        temp = env("BM_AMBIENT_C") or self.op.ask("Ambient temperature in degC")
        if record:
            self.rec(name, value, unit, meter_range=rng, method=meth, ambient_c=temp)
        return value


# ---------------------------------------------------------------------------
# OpenOCD


class OpenOCD:
    """One-shot OpenOCD commands and a TCL-RPC server session."""

    def __init__(self, logdir=None, serial=None):
        self.exe = env("BM_OPENOCD", "openocd")
        self.cfg = env("BM_OPENOCD_CFG", "board/stm32f4discovery.cfg")
        self.serial = serial
        self.logdir = pathlib.Path(logdir) if logdir else None
        self.proc = None
        self.sock = None

    def _base(self):
        cmd = [self.exe, "-f", self.cfg]
        if self.serial:
            cmd += ["-c", f"adapter serial {self.serial}"]
        return cmd

    def run(self, *cmds, timeout=60):
        args = self._base() + ["-c", "init"]
        for c in cmds:
            args += ["-c", c]
        args += ["-c", "shutdown"]
        res = subprocess.run(args, capture_output=True, text=True, timeout=timeout, check=False)
        if self.logdir:
            with open(self.logdir / "openocd.log", "a", encoding="utf-8") as f:
                f.write("$ " + " ".join(args) + "\n" + res.stderr + res.stdout + "\n")
        if res.returncode != 0:
            raise RuntimeError(f"openocd failed ({res.returncode}): {res.stderr[-800:]}")
        return res.stderr + res.stdout

    def program(self, elf):
        return self.run(f"program {elf} verify reset", timeout=120)

    def reset(self):
        """Hardware reset through the ST-LINK (NRST)."""
        return self.run("reset run")

    # TCL RPC server (port 6666): stays attached, so C_DEBUGEN is set.
    def start(self, port=None):
        port = int(port or env("BM_OPENOCD_TCL_PORT", "6666"))
        args = self._base() + ["-c", f"tcl_port {port}", "-c", "gdb_port disabled", "-c", "telnet_port disabled",
                               "-c", "init"]
        log = open(self.logdir / "openocd-server.log", "a", encoding="utf-8") if self.logdir else subprocess.DEVNULL
        self.proc = subprocess.Popen(args, stdout=log, stderr=log)
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            try:
                self.sock = socket.create_connection(("127.0.0.1", port), timeout=2)
                return self
            except OSError:
                time.sleep(0.2)
        raise RuntimeError("openocd TCL port did not open")

    def cmd(self, text, timeout=30):
        self.sock.settimeout(timeout)
        self.sock.sendall(text.encode() + b"\x1a")
        buf = b""
        while not buf.endswith(b"\x1a"):
            chunk = self.sock.recv(4096)
            if not chunk:
                break
            buf += chunk
        return buf[:-1].decode(errors="replace")

    def read32(self, addr):
        out = self.cmd(f"capture {{mdw 0x{addr:08x}}}")
        m = re.search(r":\s*([0-9a-fA-F]{8})", out)
        if not m:
            raise RuntimeError(f"mdw 0x{addr:08x}: {out}")
        return int(m.group(1), 16)

    def read16(self, addr):
        out = self.cmd(f"capture {{mdh 0x{addr:08x}}}")
        m = re.search(r":\s*([0-9a-fA-F]{4})", out)
        if not m:
            raise RuntimeError(f"mdh 0x{addr:08x}: {out}")
        return int(m.group(1), 16)

    def write32(self, addr, value):
        return self.cmd(f"mww 0x{addr:08x} 0x{value:08x}")

    def pc(self):
        out = self.cmd("capture {reg pc}")
        m = re.search(r"0x([0-9a-fA-F]+)", out)
        return int(m.group(1), 16) if m else None

    def stop(self):
        try:
            if self.sock:
                self.cmd("shutdown", timeout=5)
        except OSError:
            pass
        if self.sock:
            self.sock.close()
            self.sock = None
        if self.proc:
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
            self.proc = None


DHCSR = 0xE000EDF0
DHCSR_C_DEBUGEN = 1 << 0
DHCSR_S_HALT = 1 << 17
DHCSR_S_RESET_ST = 1 << 25
DBGMCU_CR = 0xE0042004
DBGMCU_APB1_FZ = 0xE0042008
DBG_WWDG_STOP = 1 << 11
DBG_IWDG_STOP = 1 << 12
IWDG_KR = 0x40003000


# ---------------------------------------------------------------------------
# The board


class RecordingClient(protocol.Client):
    """bmtool Client that also writes a timestamped TX/RX transcript."""

    def __init__(self, url, transcript, baud=115200, **kw):
        self._tfile = open(transcript, "a", encoding="ascii")
        self._t0 = time.monotonic()
        super().__init__(url, baud=baud, **kw)
        raw_read = self.port.read

        def read(n):
            data = raw_read(n)
            if data:
                self._log("RX", data)
            return data

        self.port.read = read

    def _log(self, tag, data):
        try:
            self._tfile.write(f"{time.monotonic() - self._t0:10.4f} {tag} {data.hex()}\n")
        except ValueError:
            pass

    def send_raw(self, data: bytes):
        if self.corrupt_tx:
            data = self.corrupt_tx(data)
        self._log("TX", data)
        self.port.write(data)

    def close(self):
        super().close()
        self._tfile.close()


class Board:
    """One STM32F407G-DISC1 running test_agent, reached through a CP2102."""

    def __init__(self, name, url, rec, ocd, elf, baud=115200):
        self.name = name
        self.url = url
        self.rec = rec
        self.ocd = ocd
        self.elf = pathlib.Path(elf)
        self.baud = baud
        self.client = None
        self.banners = []

    # connection
    def open(self, baud=None):
        if baud:
            self.baud = baud
        self.client = RecordingClient(self.url, self.rec.path(f"transcript-{self.name}.txt"), baud=self.baud)
        return self.client

    def close(self):
        if self.client:
            self.dump()
            self.client.close()
            self.client = None

    def reopen(self, baud=None):
        self.close()
        return self.open(baud)

    def dump(self):
        """Decode everything received so far into frames.txt and logs.txt."""
        raw = bytes(self.client.raw_log)
        reader = framing.FrameReader()
        frames = reader.feed(raw)
        with open(self.rec.path(f"frames-{self.name}.txt"), "w", encoding="utf-8") as f:
            for fr in frames:
                f.write(repr(fr) + "\n")
            f.write(f"# undecodable chunks: {reader.errors}\n")
        decoder = None
        try:
            from bmtool import logdec

            decoder = logdec.Decoder(str(self.elf))
        except Exception:  # missing ELF or pyelftools: keep raw records
            decoder = None
        with open(self.rec.path(f"logs-{self.name}.txt"), "w", encoding="utf-8") as f:
            for fr in frames:
                if fr.type == protocol.LOG:
                    f.write((decoder.decode(fr.body) if decoder else fr.body.hex()) + "\n")
        with open(self.rec.path(f"text-{self.name}.txt"), "wb") as f:
            f.write(raw)

    # requests
    def __getattr__(self, item):
        # Delegate request(), info(), stats(), test_run(), fault(), ...
        if item.startswith("_") or self.__dict__.get("client") is None:
            raise AttributeError(item)
        return getattr(self.client, item)

    def mark(self):
        """Offset into the receive log, for 'what arrived after this point'."""
        return len(self.client.raw_log)

    def received_since(self, mark):
        return bytes(self.client.raw_log[mark:])

    def wait_for(self, needle, mark=0, timeout=5.0):
        needle = needle.encode() if isinstance(needle, str) else needle
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            data = bytes(self.client.raw_log[mark:])
            i = data.find(needle)
            if i >= 0:
                end = data.find(b"\r\n", i)
                return data[i:end if end > 0 else None].decode(errors="replace")
            time.sleep(0.01)
        return None

    def wait_boot(self, mark, timeout=5.0):
        """Wait for the boot banner after `mark` and for PING to answer."""
        line = self.wait_for("stm32-bare-metal ", mark, timeout)
        if line is not None:
            self.banners.append(line)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                if self.client.ping():
                    return line
            except protocol.ProtocolError:
                pass
        raise AssertionError(f"{self.name}: no PING answer within {timeout} s after reset")

    def alive(self):
        try:
            return self.client.ping()
        except protocol.ProtocolError:
            return False

    def soft_reset(self, timeout=5.0):
        """RESET command (software reset, reason HOST) and wait for the banner."""
        m = self.mark()
        self.client.request(protocol.RESET, timeout=0.5)
        return self.wait_boot(m, timeout)

    def pin_reset(self, timeout=5.0):
        """NRST through the ST-LINK and wait for the banner."""
        m = self.mark()
        self.ocd.reset()
        return self.wait_boot(m, timeout)

    def flash(self, elf):
        self.ocd.program(str(elf))
        self.elf = pathlib.Path(elf)

    def stats_named(self):
        st, blocks = self.client.stats()
        assert st == protocol.OK, f"STATS status {st}"
        out = {}
        for bid, vals in blocks.items():
            name, fields = STATS_FIELDS.get(bid, (f"block{bid}", []))
            out[name] = {fields[i] if i < len(fields) else f"v{i}": v for i, v in enumerate(vals)}
        return out

    def tr(self, name, args=b"", timeout=1.0, expect_ok=True):
        """TEST_RUN by name; fails clearly when the firmware lacks it."""
        if name not in protocol.TR:
            pytest.fail(f"TEST_RUN '{name}' is not in bmtool's TR table (see {README}, bench TEST_RUN commands)")
        st, body = self.client.test_run(name, args, timeout=timeout)
        if st == -15:
            pytest.fail(f"TEST_RUN '{name}' answered UNSUPPORTED: the firmware does not serve it yet ({README})")
        if expect_ok:
            assert st == protocol.OK, f"TEST_RUN {name}: status {protocol.ERR.get(st, st)}"
        return st, body

    def req(self, ftype, body=b"", timeout=None, expect_ok=True):
        st, payload = self.client.request(ftype, body, timeout=timeout)
        if expect_ok:
            assert st == protocol.OK, f"request 0x{ftype:02x}: status {protocol.ERR.get(st, st)}"
        return st, payload

    def crash(self, slot=0xFF):
        st, data = self.client.get_crash(slot)
        if st != protocol.OK or data is None:
            return None
        return bm_crash.parse(data)

    def clear_crash(self):
        return self.client.request(protocol.CLEAR_CRASH)

    def gpio_set(self, port, pin, level):
        return self.req(protocol.GPIO_SET, bytes([PORT[port], pin, 1 if level else 0]))

    def gpio_get(self, port, pin):
        _st, b = self.req(protocol.GPIO_GET, bytes([PORT[port], pin]))
        return b[0], b[1]

    def pwm(self, ch, freq_hz, duty_permille):
        return self.req(protocol.PWM_SET, bytes([ch]) + struct.pack("<IH", freq_hz, duty_permille))

    def ic_read(self):
        _st, b = self.req(protocol.IC_READ)
        return struct.unpack("<II", b[:8])

    def adc_read(self):
        _st, b = self.req(protocol.ADC_READ)
        seq, temp_c10, vdda, ext, r0, r1, r2 = struct.unpack("<IhHHHHH", b[:16])
        return {"seq": seq, "temp_c": temp_c10 / 10.0, "vdda_mv": vdda, "ext_mv": ext, "raw": (r0, r1, r2)}

    def i2c(self, addr7, wr=b"", rd=0, expect_ok=True):
        return self.req(protocol.I2C_XFER, bytes([addr7, len(wr), rd]) + bytes(wr), expect_ok=expect_ok)

    def spi(self, data, expect_ok=True):
        return self.req(protocol.SPI_XFER, bytes(data), expect_ok=expect_ok)

    def can_send(self, can_id, data=b"", ext=False, rtr=False, dlc=None):
        dlc = len(data) if dlc is None else dlc
        body = struct.pack("<I", can_id) + bytes([(1 if ext else 0) | (2 if rtr else 0), dlc]) + bytes(data)
        return self.client.request(protocol.CAN_SEND, body)

    def can_poll(self):
        """Frames received since the last poll: list of (id, ext, rtr, dlc, fmi, data)."""
        _st, b = self.req(protocol.CAN_EVENT)
        out = []
        for o in range(0, len(b) - 14, 15):
            cid = struct.unpack_from("<I", b, o)[0]
            fl, dlc, fmi = b[o + 4], b[o + 5], b[o + 6]
            out.append((cid, bool(fl & 1), bool(fl & 2), dlc, fmi, bytes(b[o + 7:o + 7 + dlc])))
        return out

    def flash_test(self, op, arg=None, timeout=10.0):
        body = bytes([op]) + (struct.pack("<H", arg) if arg is not None else b"")
        return self.client.request(protocol.FLASH_TEST, body, timeout=timeout, retries=0)

    def lowpower(self, mode, wake_mask, secs=1, timeout=None):
        timeout = timeout if timeout is not None else secs + 3.0
        return self.client.request(protocol.LOWPOWER, bytes([mode, wake_mask, secs]), timeout=timeout, retries=0)


# ---------------------------------------------------------------------------
# ELF and source helpers


def elf_symbol(elf, name):
    from elftools.elf.elffile import ELFFile

    with open(elf, "rb") as f:
        e = ELFFile(f)
        sym = e.get_section_by_name(".symtab")
        for s in sym.get_symbol_by_name(name) or []:
            return s["st_value"]
    raise KeyError(name)


def elf_read(elf, addr, n):
    """Bytes at a load address from the ELF's PROGBITS sections."""
    from elftools.elf.elffile import ELFFile

    with open(elf, "rb") as f:
        e = ELFFile(f)
        for sec in e.iter_sections():
            a = sec["sh_addr"]
            if sec["sh_type"] == "SHT_PROGBITS" and a <= addr < a + sec["sh_size"]:
                data = sec.data()
                return data[addr - a:addr - a + n]
    raise KeyError(hex(addr))


def addr2line(elf, addr):
    """(function, file, line) for an address, or (None, None, None)."""
    out = bm_crash.addr2line(str(elf), [addr & ~1])
    if not out:
        return None, None, None
    m = re.match(r"(\S+) at (.+?):(\d+)", out[0])
    if not m:
        return None, None, None
    return m.group(1), os.path.basename(m.group(2)), int(m.group(3))


def case_block_lines(src, case_label):
    """Line range (first, last) of a 'case LABEL:' block in a C source file."""
    lines = pathlib.Path(src).read_text().splitlines()
    start = None
    for i, ln in enumerate(lines, 1):
        if start is None and re.search(rf"\bcase {case_label}\s*:", ln):
            start = i
            continue
        if start is not None and (re.search(r"^\s*(case \w+|default)\s*:", ln)):
            return start, i - 1
    if start is None:
        raise KeyError(case_label)
    return start, len(lines)


def ppm(measured, nominal):
    return (measured - nominal) / nominal * 1e6


def pct(measured, nominal):
    return (measured - nominal) / nominal * 100.0


# ---------------------------------------------------------------------------
# Fault kinds (apps/test_agent/fault_inject.h) and what each must produce
# (spec section 7.6). 'where' names the address that points at the
# injection site: pc, lr (the call site when the PC is the bad target) or
# assert_pc. 'case' is the case label in fault_inject.c.
FAULTS = {
    "null_read": {"reason": "MEMMANAGE", "bits": ["DACCVIOL", "MMARVALID"], "where": "pc",
                  "case": "BM_FI_NULL_READ"},
    "unmapped_read": {"reason": "BUSFAULT", "bits": ["PRECISERR", "BFARVALID"], "where": "pc",
                      "case": "BM_FI_UNMAPPED_READ"},
    "thumb_clear": {"reason": "USAGEFAULT", "bits": ["INVSTATE"], "where": "lr", "case": "BM_FI_THUMB_CLEAR"},
    "unmapped_write": {"reason": "BUSFAULT", "bits": [], "where": "pc", "case": "BM_FI_UNMAPPED_WRITE"},
    "div_zero": {"reason": "USAGEFAULT", "bits": ["DIVBYZERO"], "where": "pc", "case": "BM_FI_DIV_ZERO"},
    "unaligned": {"reason": "USAGEFAULT", "bits": ["UNALIGNED"], "where": "pc", "case": "BM_FI_UNALIGNED"},
    "udf": {"reason": "USAGEFAULT", "bits": ["UNDEFINSTR"], "where": "pc", "case": "BM_FI_UDF"},
    "nocp": {"reason": "USAGEFAULT", "bits": ["NOCP"], "where": "pc", "case": "BM_FI_NOCP"},
    "fpu_context": {"reason": "USAGEFAULT", "bits": ["UNDEFINSTR"], "where": "pc",
                    "case": "BM_FI_FPU_CONTEXT_FAULT", "flags": ["FPU_FRAME"]},
    "assert_main": {"reason": "ASSERT", "bits": [], "where": "assert_pc", "case": "BM_FI_ASSERT_MAIN"},
    "assert_isr": {"reason": "ASSERT", "bits": [], "where": "assert_pc", "function": "TIM7_IRQHandler"},
    "unhandled_irq": {"reason": "UNHANDLED_IRQ", "bits": [], "where": None, "vector": 16 + 79},
    "corrupt_msp": {"reason": None, "bits": [], "where": None, "flags": ["FRAME_INVALID"]},
}
