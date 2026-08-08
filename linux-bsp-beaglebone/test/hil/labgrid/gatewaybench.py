# SPDX-License-Identifier: Apache-2.0
"""Bench methods of GatewayStrategy that need more than power and console
(M14h, pending hardware): the SD mux, relays on the button, S2, the node's
NRST and the CAN short, the lamp and lid over the sensor, the logic
analyzer, and switching the board between images.

Each method looks its labgrid driver up by protocol and name when it is
called. A bench (or bench.yaml) without that part makes the test skip with
"pending hardware: ..." instead of failing with an AttributeError; the
names to give the drivers in bench.yaml are in HARDWARE below.
"""
import os
import pathlib
import re
import time

import pytest

# driver name in bench.yaml -> what it is
HARDWARE = {
    "sdmux": "USBSDWireDriver: the SD card between the bench PC (host) and the board (dut)",
    "s2": "DigitalOutputProtocol: relay across the BBB boot button S2 (boot from SD)",
    "button": "DigitalOutputProtocol: relay across the gw-status button on P8.12",
    "can-short": "DigitalOutputProtocol: relay shorting CANH to CANL",
    "lamp": "DigitalOutputProtocol: the room-light lamp over the sensor",
    "lid": "DigitalOutputProtocol: servo lid over the sensor (closed = True)",
    "torch": "DigitalOutputProtocol: the bright LED torch over the sensor",
    "node1-reset": "DigitalOutputProtocol: relay on node 1's NRST",
    "eth-cut": "DigitalOutputProtocol: relay opening the Ethernet cable's pairs",
    "la": "SigrokDriver: the 8-channel logic analyzer",
    "storage": "USBStorageDriver: the SD card as a block device while on the host",
}

# images for boot_image(): directory of each variant's sdcard.img
IMAGE_DIRS = {
    "stock": "bbb_gateway",
    "production": "bbb_gateway",
    "preempt": "bbb_gateway_preempt",
    "rt": "bbb_gateway_rt",
    "debug": "bbb_gateway_debug",
}

# logic analyzer channel of each signal (test/captures/README.md)
LA_CHANNELS = {"P8.11": "D1", "P8.14": "D5"}

LIGHT = {  # lid, lamp, torch
    "dark": (True, False, False),
    "room": (False, True, False),
    "torch": (False, True, True),
}


def pending(what):
    pytest.skip(f"pending hardware: {what} ({HARDWARE.get(what, what)}) not on this bench")


class LaCapture:
    """Edges of one logic analyzer capture: rows are sigrok CSV dicts with a
    'time' column in seconds and one column per channel."""

    def __init__(self, rows, channel):
        self.channel = channel
        self.edges = []      # (time, new level)
        last = None
        for r in rows:
            try:
                t, v = float(r["time"]), int(r[channel])
            except (KeyError, TypeError, ValueError):
                continue
            if last is not None and v != last:
                self.edges.append((t, v))
            last = v

    def highs(self):
        """Durations of the high pulses, in seconds."""
        out, rise = [], None
        for t, v in self.edges:
            if v:
                rise = t
            elif rise is not None:
                out.append(t - rise)
                rise = None
        return out

    def lows(self):
        out, fall = [], None
        for t, v in self.edges:
            if not v:
                fall = t
            elif fall is not None:
                out.append(t - fall)
                fall = None
        return out

    def frequency(self):
        """Mean rate of rising edges, in Hz."""
        rises = [t for t, v in self.edges if v]
        if len(rises) < 2:
            return 0.0
        return (len(rises) - 1) / (rises[-1] - rises[0])

    def duty(self):
        h, low = self.highs(), self.lows()
        if not h or not low:
            return 0.0
        mh, ml = sum(h) / len(h), sum(low) / len(low)
        return mh / (mh + ml)


class GatewayBenchMixin:
    _last_boot_log = ""

    # ---- helpers --------------------------------------------------------

    def _driver(self, protocol, name):
        try:
            return self.target.get_driver(protocol, name=name)
        except Exception:  # labgrid raises NoDriverFoundError
            pending(name)
            return None

    def _output(self, name, value):
        self._driver("DigitalOutputProtocol", name).set(value)

    def _capture_until(self, until, timeout):
        """Read the console until `until`, return everything read, log in."""
        _, before, _, after = self.console.expect(until, timeout=timeout)
        text = before + after
        if isinstance(text, bytes):
            text = text.decode(errors="replace")
        self._last_boot_log = text
        self.target.activate(self.shell)
        self.shell.run("systemctl is-system-running --wait", timeout=self.boot_timeout)
        self.status = type(self.status).shell
        return text

    # ---- boot media and images -----------------------------------------

    def boot_from(self, medium):
        """Make the next power-on boot from "sd" (card on the board, S2 held
        during power-on) or "emmc" (card switched to the host, so the ROM
        finds only the eMMC). Call with the board off."""
        mux = self._driver("USBSDWireDriver", "sdmux")
        if medium == "emmc":
            mux.set_mode("host")
            self._boot_s2 = False
        elif medium == "sd":
            mux.set_mode("dut")
            self._driver("DigitalOutputProtocol", "s2")
            self._boot_s2 = True
        else:
            raise ValueError(medium)

    def _power_on_with_s2(self):
        if getattr(self, "_boot_s2", False):
            self._output("s2", True)
            self._power_on()
            time.sleep(2.0)          # the ROM samples SYSBOOT at reset
            self._output("s2", False)
        else:
            self._power_on()

    def boot_image(self, variant):
        """Write the sdcard.img of a build variant (stock, preempt, rt, debug)
        to the card through the SD mux and boot it. Images come from
        $GW_HIL_IMAGES/<build dir>/images/sdcard.img (default ~/bsp-build/out)."""
        if variant not in IMAGE_DIRS:
            raise ValueError(f"unknown image {variant}")
        root = pathlib.Path(os.environ.get("GW_HIL_IMAGES",
                                           os.path.expanduser("~/bsp-build/out")))
        img = root / IMAGE_DIRS[variant] / "images/sdcard.img"
        if not img.exists():
            pytest.skip(f"pending build: {img} not built")
        mux = self._driver("USBSDWireDriver", "sdmux")
        storage = self._driver("USBStorageDriver", "storage")
        self.transition("off")
        mux.set_mode("host")
        storage.write_image(str(img))
        mux.set_mode("dut")
        self._boot_s2 = True
        self._driver("DigitalOutputProtocol", "s2")
        return self.capture_boot()

    # ---- console captures ----------------------------------------------

    def capture_boot(self, until="login:", timeout=None):
        """Power-cycle and return the console from reset to the login
        prompt (SPL, U-Boot, kernel and systemd output); ends logged in."""
        self.target.deactivate(self.shell)
        self._power_off()
        self.target.activate(self.console)
        self._power_on_with_s2()
        return self._capture_until(until, timeout or self.boot_timeout)

    def power_on_expect(self, pattern, timeout=120):
        """Power on from off and return the first console text matching
        `pattern` (a regex), without logging in: for cutting power again
        at a known point of the boot (T-FI-03)."""
        self.target.deactivate(self.shell)
        self._power_off()
        self.target.activate(self.console)
        self._power_on_with_s2()
        _, _, match, _ = self.console.expect(pattern, timeout=timeout)
        text = match.group(0)
        return text.decode(errors="replace") if isinstance(text, bytes) else text

    def console_ticks(self, seconds):
        """Make the logged-in board print its wall clock every 0.2 s for
        `seconds` and return the last value read (seconds since the epoch),
        or None. The board is left printing: cut the power next (T-FI-05)."""
        self.console.write(b"while :; do echo GWT=$(date +%s.%N); sleep 0.2; done\n")
        end = time.monotonic() + seconds
        buf = b""
        while time.monotonic() < end:
            try:
                buf += self.console.read(size=4096, timeout=0.2)
            except Exception:  # pexpect.TIMEOUT when nothing arrived
                pass
        ticks = re.findall(rb"GWT=(\d+\.\d+)", buf)
        return float(ticks[-1]) if ticks else None

    def wait_reset_and_capture(self, timeout, until="login:"):
        """Without touching the power, wait for the board to reset by itself
        (the SPL banner on the console) and return (seconds until the
        banner, the console from the banner to `until`); ends logged in.
        For the watchdog test (T-HIL-44)."""
        self.target.deactivate(self.shell)
        t0 = time.monotonic()
        self.console.expect(r"U-Boot SPL", timeout=timeout)
        waited = time.monotonic() - t0
        return waited, self._capture_until(until, self.boot_timeout)

    def set_ethernet_link(self, up):
        """Connect (True) or cut (False) the Ethernet cable through the relay
        in its pairs (T-HIL-45)."""
        self._output("eth-cut", not up)

    def last_boot_log(self):
        """The console of the last boot captured by capture_boot(),
        reboot_and_capture() or boot_image()."""
        return self._last_boot_log

    def reboot_and_capture(self, until="login:", timeout=None):
        """systemctl reboot, then the console until `until` (all U-Boot
        attempts, trial boots and a rollback included); ends logged in."""
        self.console.write(b"systemctl reboot\n")
        self.target.deactivate(self.shell)
        return self._capture_until(until, timeout or self.boot_timeout)

    # ---- relays ---------------------------------------------------------

    def press_button(self, seconds):
        """Close the button relay for `seconds`, then wait out the release."""
        self._output("button", True)
        time.sleep(seconds)
        self._output("button", False)
        time.sleep(0.3)

    def short_can(self, seconds):
        """Short CANH to CANL for `seconds` (bus-off, T-FI-07)."""
        self._output("can-short", True)
        time.sleep(seconds)
        self._output("can-short", False)

    def reset_node(self, node):
        """Pulse the node's NRST through its relay."""
        self._output(f"node{node}-reset", True)
        time.sleep(0.1)
        self._output(f"node{node}-reset", False)

    def light(self, condition, settle_s=1.0):
        """dark (lid closed), room (lamp) or torch (lamp and torch)."""
        lid, lamp, torch = LIGHT[condition]
        self._output("lid", lid)
        self._output("lamp", lamp)
        self._output("torch", torch)
        time.sleep(settle_s)

    # ---- logic analyzer --------------------------------------------------

    def capture_la(self, signal, seconds, samplerate="100k"):
        """Capture `signal` (a header pin, see LA_CHANNELS) for `seconds`."""
        la = self._driver("SigrokDriver", "la")
        path = pathlib.Path(os.environ.get("GW_HIL_RESULTS", "test/results")) / "la.sr"
        path.parent.mkdir(parents=True, exist_ok=True)
        la.capture(str(path), samplerate=samplerate)
        time.sleep(seconds)
        return LaCapture(la.stop(), LA_CHANNELS[signal])
