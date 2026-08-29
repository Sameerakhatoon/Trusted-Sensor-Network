#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Play the two AS7341 behaviours the driver waits for, on i2c-stub (T-QEMU-06).

    as7341_emu.py BUS avalid|noavalid [READY_FILE]

READY_FILE is created once the loop runs: python3 takes seconds to start
under TCG, and a read issued before that meets the 100 ms SMUX timeout.

Clears SMUXEN (ENABLE 0x80 bit 4) once the driver sets it, as the device
does when the SMUX RAM is loaded, and with "avalid" keeps AVALID (STATUS2
0xA3 bit 6) set. It talks to /dev/i2c-BUS through the SMBus ioctl and polls
every millisecond: the shell loop it replaces started i2cget and i2cset on
every pass, which under QEMU's TCG often took longer than the driver's
100 ms SMUX timeout, so step 3 of the test failed at random.
"""
import ctypes
import fcntl
import os
import sys
import time

I2C_SLAVE_FORCE = 0x0706
I2C_SMBUS = 0x0720
I2C_SMBUS_READ, I2C_SMBUS_WRITE = 1, 0
I2C_SMBUS_BYTE_DATA = 2
ADDR = 0x39
ENABLE, SMUXEN = 0x80, 0x10
STATUS2, AVALID = 0xA3, 0x40


class SmbusData(ctypes.Union):
    _fields_ = [("byte", ctypes.c_uint8), ("word", ctypes.c_uint16),
                ("block", ctypes.c_uint8 * 34)]


class SmbusIoctl(ctypes.Structure):
    _fields_ = [("read_write", ctypes.c_uint8), ("command", ctypes.c_uint8),
                ("size", ctypes.c_uint32), ("data", ctypes.POINTER(SmbusData))]


class Bus:
    def __init__(self, bus):
        self.fd = os.open(f"/dev/i2c-{bus}", os.O_RDWR)
        fcntl.ioctl(self.fd, I2C_SLAVE_FORCE, ADDR)
        self.data = SmbusData()

    def _xfer(self, rw, reg):
        req = SmbusIoctl(rw, reg, I2C_SMBUS_BYTE_DATA, ctypes.pointer(self.data))
        fcntl.ioctl(self.fd, I2C_SMBUS, req)

    def read(self, reg):
        self._xfer(I2C_SMBUS_READ, reg)
        return self.data.byte

    def write(self, reg, val):
        self.data.byte = val
        self._xfer(I2C_SMBUS_WRITE, reg)


def main():
    bus, mode = sys.argv[1], sys.argv[2]
    if mode not in ("avalid", "noavalid"):
        sys.exit("usage: as7341_emu.py BUS avalid|noavalid")
    dev = Bus(bus)
    ready = sys.argv[3] if len(sys.argv) > 3 else None
    while True:
        v = dev.read(ENABLE)
        if v & SMUXEN:
            dev.write(ENABLE, v & ~SMUXEN)
        if mode == "avalid" and not dev.read(STATUS2) & AVALID:
            dev.write(STATUS2, AVALID)
        if ready:
            open(ready, "w").close()
            ready = None
        time.sleep(0.001)


if __name__ == "__main__":
    main()
