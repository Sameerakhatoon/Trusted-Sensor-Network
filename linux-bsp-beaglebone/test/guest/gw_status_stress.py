#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""T-HIL-27, KUI-ST-10: stress the gw-status file operations from one
process; the test starts two copies at once on the debug kernel and then
checks dmesg for KASAN and lockdep reports.

    gw_status_stress.py <cycles>

Each cycle opens /dev/gw-status, polls it without waiting, reads it
non-blocking, gets the state, sets a random valid pattern and sometimes an
invalid one, and closes it. Any errno other than the documented ones
(EAGAIN on an empty queue, EINVAL for a bad pattern) fails the run.
"""
import errno
import fcntl
import os
import random
import select
import struct
import sys

DEV = "/dev/gw-status"


def _IOC(d, t, nr, size):
    return (d << 30) | (size << 16) | (ord(t) << 8) | nr


SET_PATTERN = _IOC(1, "g", 1, 4)
GET_STATE = _IOC(2, "g", 2, 16)
EVENT_SIZE = 16
PATTERNS = 5      # GW_PAT_COUNT


def cycle(rng):
    fd = os.open(DEV, os.O_RDWR | os.O_NONBLOCK)
    try:
        p = select.poll()
        p.register(fd, select.POLLIN)
        p.poll(0)
        try:
            data = os.read(fd, EVENT_SIZE * rng.randint(1, 4))
            if len(data) % EVENT_SIZE:
                raise RuntimeError("partial record of %d bytes" % len(data))
        except BlockingIOError:
            pass
        buf = bytearray(16)
        fcntl.ioctl(fd, GET_STATE, buf)
        pattern = struct.unpack("=IIII", buf)[0]
        if pattern >= PATTERNS:
            raise RuntimeError("GET_STATE pattern %d" % pattern)
        fcntl.ioctl(fd, SET_PATTERN, struct.pack("=I", rng.randrange(PATTERNS)))
        if rng.random() < 0.1:
            try:
                fcntl.ioctl(fd, SET_PATTERN, struct.pack("=I", PATTERNS + rng.randrange(100)))
                raise RuntimeError("invalid pattern accepted")
            except OSError as e:
                if e.errno != errno.EINVAL:
                    raise
    finally:
        os.close(fd)


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 1000
    rng = random.Random(os.getpid())
    for i in range(n):
        try:
            cycle(rng)
        except (OSError, RuntimeError) as e:
            print("gw_status_stress FAIL at cycle %d: %s" % (i, e))
            return 1
    with open("/sys/class/misc/gw-status/pattern", "w") as f:
        f.write("off")
    print("gw_status_stress PASS %d cycles" % n)
    return 0


if __name__ == "__main__":
    sys.exit(main())
