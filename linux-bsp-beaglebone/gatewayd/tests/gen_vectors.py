#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Reference vectors for the decoder tests, computed with cantools.

    gen_vectors.py <node.dbc> <outdir>

bits.txt (T-HOST-01, T-HOST-02): one line per case
    <I|M> <start_bit> <length> <signed 0|1> <data hex16> <raw value>
  covering every start bit and every length 1..32 for Intel, and every
  valid Motorola start bit for a spread of lengths, against random data.

dbc.txt (T-HOST-02): one frame per message of repo 3's node.dbc with random
physical values, encoded and then decoded by cantools:
    <message> <can_id hex> <data hex16> <signal>=<value> ...
The C test decodes the same bytes with the table generated from
can_ids.yaml and must get the same values, which ties the YAML generator
to the DBC that repo 3 generates from the same YAML.
"""
import random
import sys

import cantools
from cantools.database.can import Message, Signal


def raw_ref(order, start, length, signed, data):
    sig = Signal("s", start=start, length=length,
                 byte_order="little_endian" if order == "I" else "big_endian",
                 is_signed=signed)
    msg = Message(0x123, "m", 8, [sig], strict=False)
    return msg.decode(data, scaling=False, decode_choices=False)["s"]


def motorola_fits(start, length):
    # walk from the MSB towards the LSB in sawtooth numbering
    b = start
    for _ in range(length - 1):
        if b % 8 == 0:
            b += 15
            if b >= 64:
                return False
        else:
            b -= 1
    return True


def main(dbc_path, outdir):
    rnd = random.Random(20261114)
    lines = []
    for start in range(64):
        for length in range(1, 33):
            if start + length > 64:
                continue
            for signed in (False, True):
                data = bytes(rnd.getrandbits(8) for _ in range(8))
                lines.append("I %d %d %d %s %d" % (start, length, int(signed), data.hex(),
                                                  raw_ref("I", start, length, signed, data)))
    for start in range(64):
        for length in (1, 3, 4, 7, 8, 9, 12, 16, 20, 24, 31, 32):
            if not motorola_fits(start, length):
                continue
            for signed in (False, True):
                data = bytes(rnd.getrandbits(8) for _ in range(8))
                lines.append("M %d %d %d %s %d" % (start, length, int(signed), data.hex(),
                                                  raw_ref("M", start, length, signed, data)))
    with open(outdir + "/bits.txt", "w") as fh:
        fh.write("\n".join(lines) + "\n")

    db = cantools.database.load_file(dbc_path, strict=False)
    out = []
    for msg in db.messages:
        for _ in range(4):
            phys = {}
            for s in msg.signals:
                lo = s.minimum if s.minimum is not None else (
                    -(1 << (s.length - 1)) if s.is_signed else 0) * s.scale + s.offset
                hi = s.maximum if s.maximum is not None else (
                    ((1 << (s.length - 1)) - 1) if s.is_signed else (1 << s.length) - 1
                ) * s.scale + s.offset
                raw = rnd.randint(0, (1 << s.length) - 1)
                if s.is_signed and raw >= 1 << (s.length - 1):
                    raw -= 1 << s.length
                v = raw * s.scale + s.offset
                phys[s.name] = min(max(v, lo), hi)
            data = msg.encode(phys, scaling=True, strict=False)
            dec = msg.decode(data, decode_choices=False)
            out.append("%s %03x %s %s" % (msg.name, msg.frame_id, data.hex(),
                                          " ".join("%s=%r" % (k, float(v)) for k, v in dec.items())))
    with open(outdir + "/dbc.txt", "w") as fh:
        fh.write("\n".join(out) + "\n")
    print("bits: %d cases, dbc: %d frames" % (len(lines), len(out)))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
