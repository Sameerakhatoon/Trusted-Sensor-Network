#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Synthesize a candump -L log of node 1 (status, environment, acceleration)
with correct E2E counters and CRCs, for the replay test (T-HOST-05).

    gen_candump.py > node1.candump

It stands in for a capture from a Renode node until repo 3's firmware
runs in the whole-system emulation; then a real capture replaces it.
"""
import struct


def crc8(data):
    crc = 0xFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1D) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc ^ 0xFF


def seal(can_id, body6, counter):
    d = bytearray(body6 + bytes(6 - len(body6)))
    d.append(counter & 0x0F)
    d.append(crc8(bytes([(can_id >> 8) & 7, can_id & 0xFF]) + bytes(d)))
    return bytes(d)


def main():
    ctr = {}
    t = 1731500000.0
    for sec in range(12):
        for cid, body in (
            (0x201, bytes([1, 0x04, sec, 0, 0, 0])),                       # NODE_STATUS
            (0x181, struct.pack("<hHH", 2345, 4512, 50650)),               # ENV
        ):
            c = ctr.get(cid, 0)
            ctr[cid] = (c + 1) & 0x0F
            print("(%.6f) vcan0 %03X#%s" % (t + sec, cid, seal(cid, body, c).hex().upper()))
        for k in range(10):
            cid = 0x101
            c = ctr.get(cid, 0)
            ctr[cid] = (c + 1) & 0x0F
            body = struct.pack("<hhh", 12 + k, -8, 1003)
            print("(%.6f) vcan0 %03X#%s" % (t + sec + k * 0.1, cid, seal(cid, body, c).hex().upper()))


if __name__ == "__main__":
    main()
