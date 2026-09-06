#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""T-QEMU-07: the gw-status driver on gpio-sim lines (KUI-ST-01 to -09):
non-blocking and short reads, poll, short and long presses, the
KOBJ_CHANGE uevent with GW_BUTTON=long (and none for a short press), the
GET_STATE ioctl (pattern, button_down, press_count, dropped), SET_PATTERN
and its errors, -ENOTTY, the sysfs attributes and the kfifo overflow.

The QEMU FIT's overlay puts a gpio-sim bank where the BeagleBone has P8.11
and P8.12: line 0 is the LED (the driver drives it, the test reads the
simulated value), line 1 the button (the test pulls it; active low, so
pull-down means pressed).
"""
import errno
import fcntl
import glob
import os
import select
import socket
import struct
import sys
import time

DEV = "/dev/gw-status"
SYS = "/sys/class/misc/gw-status"


def _IOC(d, t, nr, size):
    return (d << 30) | (size << 16) | (ord(t) << 8) | nr


SET_PATTERN = _IOC(1, "g", 1, 4)
GET_STATE = _IOC(2, "g", 2, 16)
CLEAR_STATS = _IOC(0, "g", 3, 0)
EVENT = struct.Struct("=QII")


def fail(msg):
    print("T-QEMU-07 FAIL:", msg)
    sys.exit(1)


def sim_line(n):
    paths = glob.glob("/sys/devices/platform/gpio-sim*/gpiochip*/sim_gpio%d" % n)
    if not paths:
        fail("gpio-sim line %d not found" % n)
    return paths[0]


BUTTON = sim_line(1)
LED = sim_line(0)


def press(seconds):
    with open(BUTTON + "/pull", "w") as f:
        f.write("pull-down")
    time.sleep(seconds)
    with open(BUTTON + "/pull", "w") as f:
        f.write("pull-up")
    time.sleep(0.1)   # past the 20 ms debounce


def state(fd):
    buf = bytearray(16)
    fcntl.ioctl(fd, GET_STATE, buf)
    return struct.unpack("=IIII", buf)   # pattern, button_down, press_count, dropped


NETLINK_KOBJECT_UEVENT = 15


def uevent_socket():
    """Kernel uevents (multicast group 1), as udevd receives them."""
    s = socket.socket(socket.AF_NETLINK, socket.SOCK_DGRAM, NETLINK_KOBJECT_UEVENT)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
    s.bind((0, 1))
    return s


def gw_uevents(s, wait_s):
    """The gw-status uevents received within wait_s, as dicts."""
    out = []
    end = time.monotonic() + wait_s
    while True:
        left = end - time.monotonic()
        if left <= 0 or not select.select([s], [], [], left)[0]:
            return out
        fields = s.recv(65536).split(b"\0")
        env = dict(f.decode(errors="replace").split("=", 1) for f in fields[1:] if b"=" in f)
        if env.get("DEVPATH", "").endswith("/gw-status"):
            out.append(env)


def main():
    for _ in range(50):
        if os.path.exists(DEV):
            break
        time.sleep(0.1)
    else:
        fail("no %s (module not bound from the overlay?)" % DEV)
    with open(BUTTON + "/pull", "w") as f:
        f.write("pull-up")
    fd = os.open(DEV, os.O_RDWR | os.O_NONBLOCK)
    fcntl.ioctl(fd, CLEAR_STATS)
    while True:   # drain anything left from boot
        try:
            os.read(fd, EVENT.size)
        except BlockingIOError:
            break

    # non-blocking read of an empty queue
    try:
        os.read(fd, EVENT.size)
        fail("read on an empty queue returned data")
    except BlockingIOError:
        pass
    # reads must be whole records
    try:
        os.read(fd, 4)
        fail("short read accepted")
    except OSError as e:
        if e.errno != errno.EINVAL:
            fail("short read: %s" % e)
    print("ok 1: O_NONBLOCK -EAGAIN, short read -EINVAL")

    # poll wakes on a short press, and read returns the record
    ue = uevent_socket()
    p = select.poll()
    p.register(fd, select.POLLIN)
    press(0.2)
    if not p.poll(1000):
        fail("poll did not report the press")
    ts, typ, seq = EVENT.unpack(os.read(fd, EVENT.size))
    if typ != 1:
        fail("short press read as type %d" % typ)
    if open(SYS + "/last_event").read().strip() != "short":
        fail("last_event")
    if state(fd)[2] != 1:
        fail("GET_STATE press_count %d after one press" % state(fd)[2])
    if [e for e in gw_uevents(ue, 0.5) if "GW_BUTTON" in e]:
        fail("a short press sent a GW_BUTTON uevent")
    print("ok 2: short press, poll and read (seq %d), no uevent" % seq)

    # long press: event type 2, last_event, and one KOBJ_CHANGE uevent
    # with GW_BUTTON=long (KUI-ST-08)
    with open(BUTTON + "/pull", "w") as f:
        f.write("pull-down")
    time.sleep(0.5)
    if state(fd)[1] != 1:
        fail("GET_STATE button_down not set while held")
    time.sleep(2.8)
    with open(BUTTON + "/pull", "w") as f:
        f.write("pull-up")
    events = [e for e in gw_uevents(ue, 2.0) if "GW_BUTTON" in e]
    ue.close()
    ts, typ, seq = EVENT.unpack(os.read(fd, EVENT.size))
    if typ != 2 or open(SYS + "/last_event").read().strip() != "long":
        fail("long press")
    if len(events) != 1 or events[0].get("ACTION") != "change" or \
            events[0].get("GW_BUTTON") != "long":
        fail("uevents for the long press: %r" % events)
    if state(fd)[1:3] != (0, 2):
        fail("GET_STATE after the long press: %r" % (state(fd),))
    print("ok 3: long press, one change uevent with GW_BUTTON=long")

    # ioctls: set and get the pattern, bad values, unknown command
    fcntl.ioctl(fd, SET_PATTERN, struct.pack("=I", 1))   # on
    time.sleep(0.2)
    if open(LED + "/value").read().strip() != "1":
        fail("LED not on")
    if open(SYS + "/pattern").read().strip() != "on":
        fail("sysfs pattern after ioctl")
    if state(fd)[0] != 1:
        fail("GET_STATE pattern %d after SET_PATTERN on" % state(fd)[0])
    for bad in (5, 99):
        try:
            fcntl.ioctl(fd, SET_PATTERN, struct.pack("=I", bad))
            fail("pattern %d accepted" % bad)
        except OSError as e:
            if e.errno != errno.EINVAL:
                fail("bad pattern errno %d" % e.errno)
    try:
        fcntl.ioctl(fd, _IOC(0, "g", 9, 0))
        fail("unknown ioctl accepted")
    except OSError as e:
        if e.errno != errno.ENOTTY:
            fail("unknown ioctl errno %d" % e.errno)
    with open(SYS + "/pattern", "w") as f:
        f.write("off")
    time.sleep(0.2)
    if open(LED + "/value").read().strip() != "0":
        fail("LED not off")
    if state(fd)[0] != 0:
        fail("GET_STATE pattern %d after sysfs off" % state(fd)[0])
    print("ok 4: ioctl set/get, -EINVAL, -ENOTTY, sysfs pattern")

    # kfifo overflow: 20 presses without reading, 16 kept, 4 dropped
    fcntl.ioctl(fd, CLEAR_STATS)
    for _ in range(20):
        press(0.05)
    pattern, down, count, dropped = state(fd)
    if count != 20 or dropped != 4:
        fail("count %d dropped %d, want 20 and 4" % (count, dropped))
    n = 0
    while True:
        try:
            os.read(fd, EVENT.size)
            n += 1
        except BlockingIOError:
            break
    if n != 16:
        fail("%d records queued, want 16" % n)
    if int(open(SYS + "/press_count").read()) != 20:
        fail("press_count")
    print("ok 5: overflow drops the oldest and counts (16 kept, 4 dropped)")
    os.close(fd)
    print("T-QEMU-07 PASS")


if __name__ == "__main__":
    main()
