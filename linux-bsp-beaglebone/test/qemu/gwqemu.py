# SPDX-License-Identifier: Apache-2.0
"""Drive the QEMU gateway over its serial console.

    with Gateway(images, sd=copy_of_sdcard) as gw:
        gw.wait_login()
        out, rc = gw.run("gwctl status")
        gw.power_cut()          # SIGKILL QEMU: the emulated power cut
        gw.start(); gw.wait_login()

The SD image is a file, so it persists across a kill like a real card
across a power cut (it does not tear like flash media; T-FI notes say so).
SD helpers edit partitions offline with e2fsprogs' debugfs: inject a
bundle into /data, corrupt a slot's FIT, read the U-Boot environment.
"""
import json
import os
import pathlib
import re
import shutil
import signal
import struct
import subprocess
import time
import zlib

import pexpect

REPO = pathlib.Path(__file__).resolve().parents[2]
RUN_QEMU = REPO / "br2-external/board/qemu/run-qemu.sh"
PROMPT = "GWTEST# "


class Gateway:
    def __init__(self, images, sd, log=None, extra="", vcan=None):
        self.images = pathlib.Path(images)
        self.sd = pathlib.Path(sd)
        self.log = open(log, "a") if log else None
        self.extra = extra
        self.vcan = vcan        # join QEMU's CAN bus to this host interface
        self.child = None
        self.boots = 0

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, *exc):
        self.stop()

    def start(self):
        args = ["--sd", str(self.sd)]
        if self.vcan:
            args += ["--vcan", self.vcan]
        if self.extra:
            args += ["--extra", self.extra]
        self.child = pexpect.spawn("sh", [str(RUN_QEMU), *args, str(self.images)],
                                   encoding="utf-8", codec_errors="replace", timeout=600)
        if self.log:
            self.child.logfile_read = self.log
        self.boots += 1

    def stop(self):
        if self.child and self.child.isalive():
            self.child.kill(signal.SIGKILL)
            self.child.wait()
        self.child = None

    def power_cut(self):
        """The emulated power cut: QEMU dies without any shutdown."""
        self.stop()

    def expect(self, pattern, timeout=600):
        return self.child.expect(pattern, timeout=timeout)

    def wait_login(self, timeout=None, settle=True):
        # QEMU 8.2's emulated SD card reads at about 0.3 MB/s, so a boot on
        # the build machine takes several minutes; GW_QEMU_BOOT_TIMEOUT
        # (seconds) tunes the wait for faster or slower hosts
        if timeout is None:
            timeout = int(os.environ.get("GW_QEMU_BOOT_TIMEOUT", "1500"))
        self.child.expect(r"login:", timeout=timeout)
        self.boot_log = self.child.before   # U-Boot and kernel output of this boot
        self.child.sendline("root")
        self.child.expect(r"# ", timeout=60)
        # split the prompt in the command so that its echo cannot be
        # mistaken for the prompt itself
        self.child.sendline(f"export PS1='{PROMPT[:2]}''{PROMPT[2:]}' PAGER=cat SYSTEMD_PAGER=cat "
                            "SYSTEMD_COLORS=0; stty -echo cols 250")
        self.child.expect_exact(PROMPT, timeout=30)
        # the getty comes up long before the emulated boot has finished;
        # tests start once systemd has no jobs left ("running" or
        # "degraded", the second is for the tests to judge)
        if settle:
            self.boot_state, _ = self.run("systemctl is-system-running --wait", timeout=timeout)

    def run(self, cmd, timeout=300):
        marker = "RC=%d" % int(time.time() * 1000 % 1000000)
        self.child.sendline(f"{cmd}; echo {marker}$?")
        self.child.expect(re.escape(marker) + r"(\d+)", timeout=timeout)
        out = self.child.before
        rc = int(self.child.match.group(1))
        self.child.expect_exact(PROMPT, timeout=30)
        return out.strip(), rc

    def ok(self, cmd, timeout=300):
        out, rc = self.run(cmd, timeout)
        assert rc == 0, f"{cmd} -> {rc}\n{out}"
        return out

    def json(self, cmd, timeout=60):
        out = self.ok(cmd, timeout)
        start = out.find("{")
        return json.loads(out[start:])


# ---- SD image helpers ------------------------------------------------------

def copy_sd(images, dst):
    shutil.copyfile(pathlib.Path(images) / "sdcard.img", dst)
    return pathlib.Path(dst)


def partitions(img):
    j = json.loads(subprocess.run(["sfdisk", "-J", str(img)], capture_output=True,
                                  text=True, check=True).stdout)
    return [(p["start"] * 512, p["size"] * 512) for p in j["partitiontable"]["partitions"]]


def _extract(img, part):
    off, size = partitions(img)[part - 1]
    tmp = pathlib.Path(str(img) + ".p%d" % part)
    subprocess.run(["dd", f"if={img}", f"of={tmp}", "bs=1M", f"skip={off}", f"count={size}",
                    "iflag=skip_bytes,count_bytes", "status=none"], check=True)
    return tmp, off


def _putback(img, tmp, off):
    subprocess.run(["dd", f"if={tmp}", f"of={img}", "bs=1M", f"seek={off}",
                    "oflag=seek_bytes", "conv=notrunc", "status=none"], check=True)
    tmp.unlink()


def debugfs(img, part, cmds):
    """Run debugfs commands (writable) on partition `part` (1-based)."""
    tmp, off = _extract(img, part)
    r = subprocess.run(["/usr/sbin/debugfs", "-w", "-f", "-", str(tmp)], input="\n".join(cmds) + "\n",
                       capture_output=True, text=True)
    _putback(img, tmp, off)
    return r.stdout + r.stderr


def read_file(img, part, path):
    tmp, off = _extract(img, part)
    out = pathlib.Path(str(tmp) + ".out")
    subprocess.run(["/usr/sbin/debugfs", "-R", f"dump {path} {out}", str(tmp)],
                   capture_output=True, check=True)
    data = out.read_bytes()
    out.unlink()
    tmp.unlink()
    return data


def write_file(img, part, src, dst):
    return debugfs(img, part, [f"rm {dst}", f"write {src} {dst}"])


ENV_OFF = (0x260000, 0x280000)
ENV_SIZE = 0x20000


def read_env(img):
    """Both redundant U-Boot environment copies: [(valid, flag, dict)]"""
    raw = pathlib.Path(img).read_bytes()
    out = []
    for off in ENV_OFF:
        blk = raw[off:off + ENV_SIZE]
        crc, flag = struct.unpack_from("<IB", blk)
        data = blk[5:]
        valid = zlib.crc32(data) == crc
        kv = {}
        for item in data.split(b"\0"):
            if not item:
                break
            k, _, v = item.decode(errors="replace").partition("=")
            kv[k] = v
        out.append((valid, flag, kv))
    return out


def active_env(img):
    """The copy U-Boot would use: valid, and the newer flag if both are."""
    a, b = read_env(img)
    if a[0] and b[0]:
        # redundant env: the copy with the larger flag (mod 256) is newer
        return a[2] if ((a[1] - b[1]) & 0xFF) < 0x80 else b[2]
    return a[2] if a[0] else (b[2] if b[0] else {})
