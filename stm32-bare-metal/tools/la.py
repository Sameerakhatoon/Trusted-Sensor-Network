#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""sigrok-cli wrapper for the 8-channel fx2lafw logic analyzer.

Used by the HIL suite (tests/hil, the `la` fixture) and usable by hand:

    python3 tools/la.py capture out.sr --rate 24m --time 50
    python3 tools/la.py freq out.sr 0
    python3 tools/la.py decode out.sr uart:rx=D1:baudrate=115200 --ann uart=rx-data

The analyzer always captures all eight channels D0 to D7, so bit n of every
sample is channel Dn whatever subset a test cares about. Analysis reads the
capture back as raw samples (sigrok-cli -O binary, one byte per sample) and
finds edges in Python.

Limits that every result inherits (spec sections 4.4 and 7.5): at 24 MS/s a
sample is 41.7 ns, so an edge time is only known to +/- one sample, rise times
and analog levels are invisible, and the analyzer's own crystal (typically
+/- 20 to 50 ppm on cheap fx2lafw boards) sets the floor for frequency and
drift measurements. CAN is probed on the logic side of the transceiver.
"""
import argparse
import os
import shutil
import subprocess
import sys

DEFAULT_DRIVER = "fx2lafw"
CHANNELS = [f"D{i}" for i in range(8)]

# Default probe assignment from spec section 4.4. Timing captures move
# D4 to D7 to the trace pins TP0 to TP3 (PE7 to PE10).
WIRING_BUS = {"PA2": 0, "PA3": 1, "PB6": 2, "PB9": 3, "PA5": 4, "PA7": 5, "PD1": 6, "PD0": 7}
WIRING_TRACE = {"PA2": 0, "PA3": 1, "PB6": 2, "PB9": 3, "TP0": 4, "TP1": 5, "TP2": 6, "TP3": 7}


class AnalyzerError(Exception):
    pass


def parse_rate(rate):
    """'24m', '12M', '1m', '500k' or a number -> samples per second."""
    if isinstance(rate, (int, float)):
        return int(rate)
    s = str(rate).strip().lower().replace("hz", "")
    mult = 1
    if s.endswith("m"):
        mult, s = 1_000_000, s[:-1]
    elif s.endswith("k"):
        mult, s = 1_000, s[:-1]
    return int(float(s) * mult)


def rate_str(hz):
    if hz % 1_000_000 == 0:
        return f"{hz // 1_000_000}m"
    if hz % 1_000 == 0:
        return f"{hz // 1_000}k"
    return str(hz)


class Capture:
    """One capture file (.sr) plus helpers to analyse it."""

    def __init__(self, path, samplerate, sigrok="sigrok-cli"):
        self.path = str(path)
        self.samplerate = int(samplerate)
        self.sigrok = sigrok
        self._raw = None

    @property
    def sample_ns(self):
        return 1e9 / self.samplerate

    def raw(self):
        """All samples, one byte each (bit n = channel Dn)."""
        if self._raw is None:
            res = subprocess.run([self.sigrok, "-i", self.path, "-O", "binary"], capture_output=True, check=False)
            if res.returncode != 0:
                raise AnalyzerError(res.stderr.decode(errors="replace"))
            self._raw = res.stdout
        return self._raw

    def level(self, ch):
        """Channel ch as a bytes object of 0 and 1 values."""
        table = bytes(((i >> ch) & 1) for i in range(256))
        return self.raw().translate(table)

    def edges(self, ch, kind="rise"):
        """Sample indices of the rising ('rise'), falling ('fall') or all edges."""
        lv = self.level(ch)
        pats = {"rise": [b"\x00\x01"], "fall": [b"\x01\x00"], "both": [b"\x00\x01", b"\x01\x00"]}[kind]
        out = []
        for pat in pats:
            i = lv.find(pat)
            while i >= 0:
                out.append(i + 1)
                i = lv.find(pat, i + 1)
        return sorted(out)

    def periods_s(self, ch):
        r = self.edges(ch, "rise")
        return [(b - a) / self.samplerate for a, b in zip(r, r[1:])]

    def frequency(self, ch):
        """Mean frequency over all complete periods (first to last rising edge)."""
        r = self.edges(ch, "rise")
        if len(r) < 2:
            raise AnalyzerError(f"fewer than two rising edges on D{ch}")
        return (len(r) - 1) * self.samplerate / (r[-1] - r[0])

    def high_times_s(self, ch):
        r = self.edges(ch, "rise")
        f = self.edges(ch, "fall")
        out = []
        j = 0
        for a in r:
            while j < len(f) and f[j] <= a:
                j += 1
            if j < len(f):
                out.append((f[j] - a) / self.samplerate)
        return out

    def duty(self, ch):
        hi = self.high_times_s(ch)
        per = self.periods_s(ch)
        if not hi or not per:
            raise AnalyzerError(f"no complete period on D{ch}")
        return (sum(hi[:len(per)]) / len(per[:len(hi)])) / (sum(per) / len(per))

    def delays_s(self, ch_from, ch_to, kind_from="rise", kind_to="rise"):
        """For each edge on ch_from, time to the next edge on ch_to."""
        a = self.edges(ch_from, kind_from)
        b = self.edges(ch_to, kind_to)
        out = []
        j = 0
        for e in a:
            while j < len(b) and b[j] < e:
                j += 1
            if j < len(b):
                out.append((b[j] - e) / self.samplerate)
        return out

    def glitches(self, ch, min_s):
        """Pulses (either level) shorter than min_s seconds."""
        e = self.edges(ch, "both")
        return [(a, (b - a) / self.samplerate) for a, b in zip(e, e[1:]) if (b - a) / self.samplerate < min_s]

    def decode(self, decoder, annotations=None, extra=()):
        """Run a sigrok protocol decoder; returns the annotation lines.

        decoder is a -P spec such as 'i2c:scl=D2:sda=D3' or
        'uart:rx=D1:baudrate=115200'; annotations an -A spec such as
        'i2c=address-read:address-write:data-read:data-write'.
        """
        cmd = [self.sigrok, "-i", self.path, "-P", decoder]
        if annotations:
            cmd += ["-A", annotations]
        cmd += list(extra)
        res = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if res.returncode != 0:
            raise AnalyzerError(res.stderr)
        return [ln for ln in res.stdout.splitlines() if ln.strip()]

    def export_csv(self, out_path, decoder=None, annotations=None):
        """Write the decoded annotations (or the raw samples) as CSV text."""
        with open(out_path, "w", encoding="ascii", errors="replace") as f:
            if decoder:
                for ln in self.decode(decoder, annotations, extra=["--protocol-decoder-samplenum"]):
                    f.write(ln.replace("\t", ",") + "\n")
            else:
                res = subprocess.run([self.sigrok, "-i", self.path, "-O", "csv"], capture_output=True, text=True,
                                     check=False)
                f.write(res.stdout)
        return out_path


class Analyzer:
    """Drives sigrok-cli for one fx2lafw analyzer."""

    def __init__(self, driver=None, conn=None, sigrok=None):
        self.driver = driver or os.environ.get("BM_LA_DRIVER", DEFAULT_DRIVER)
        self.conn = conn or os.environ.get("BM_LA_CONN")
        self.sigrok = sigrok or shutil.which("sigrok-cli") or "sigrok-cli"

    def _dev(self):
        return f"{self.driver}:conn={self.conn}" if self.conn else self.driver

    def present(self):
        res = subprocess.run([self.sigrok, "--scan"], capture_output=True, text=True, check=False)
        return res.returncode == 0 and self.driver in res.stdout

    def capture(self, out_path, samplerate="24m", time_ms=None, samples=None, trigger=None, timeout=None):
        """Capture all eight channels to out_path (.sr).

        trigger: sigrok trigger spec such as 'D4=r' (rising), 'D0=f', 'D3=0'.
        With a trigger, sigrok-cli waits for it (--wait-trigger) and keeps
        the pre-trigger samples out of the file.
        """
        hz = parse_rate(samplerate)
        cmd = [self.sigrok, "-d", self._dev(), "--config", f"samplerate={rate_str(hz)}", "--channels",
               ",".join(CHANNELS), "-o", str(out_path)]
        if samples is not None:
            cmd += ["--samples", str(int(samples))]
        elif time_ms is not None:
            cmd += ["--time", f"{int(time_ms)}ms"]
        else:
            raise ValueError("give time_ms or samples")
        if trigger:
            cmd += ["--triggers", trigger, "--wait-trigger"]
        if timeout is None:
            dur = (samples / hz) if samples is not None else time_ms / 1000.0
            timeout = 30 + 2 * dur
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, check=False)
        if res.returncode != 0 or not os.path.exists(out_path):
            raise AnalyzerError(f"sigrok-cli failed: {' '.join(cmd)}\n{res.stderr}")
        return Capture(out_path, hz, self.sigrok)

    def start(self, out_path, samplerate="24m", time_ms=1000, trigger=None):
        """Start a capture in the background; returns (Popen, Capture)."""
        hz = parse_rate(samplerate)
        cmd = [self.sigrok, "-d", self._dev(), "--config", f"samplerate={rate_str(hz)}", "--channels",
               ",".join(CHANNELS), "-o", str(out_path), "--time", f"{int(time_ms)}ms"]
        if trigger:
            cmd += ["--triggers", trigger, "--wait-trigger"]
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        return proc, Capture(out_path, hz, self.sigrok)

    @staticmethod
    def finish(proc, timeout=120):
        _out, err = proc.communicate(timeout=timeout)
        if proc.returncode != 0:
            raise AnalyzerError(err.decode(errors="replace"))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("capture")
    c.add_argument("out")
    c.add_argument("--rate", default="24m")
    c.add_argument("--time", type=int, default=100, help="milliseconds")
    c.add_argument("--trigger")
    f = sub.add_parser("freq")
    f.add_argument("file")
    f.add_argument("channel", type=int)
    f.add_argument("--rate", default="24m")
    d = sub.add_parser("decode")
    d.add_argument("file")
    d.add_argument("decoder")
    d.add_argument("--ann")
    d.add_argument("--rate", default="24m")
    a = ap.parse_args(argv)
    if a.cmd == "capture":
        cap = Analyzer().capture(a.out, a.rate, time_ms=a.time, trigger=a.trigger)
        print(cap.path)
    elif a.cmd == "freq":
        print(f"{Capture(a.file, parse_rate(a.rate)).frequency(a.channel):.3f} Hz")
    elif a.cmd == "decode":
        print("\n".join(Capture(a.file, parse_rate(a.rate)).decode(a.decoder, a.ann)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
