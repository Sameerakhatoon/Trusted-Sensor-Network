# SPDX-License-Identifier: Apache-2.0
"""bmtool: command line for the device protocol.

  bmtool --port /dev/ttyUSB0 ping
  bmtool --port socket://localhost:3456 info
  bmtool --port ... crash [--slot N] [--elf-dir build/fw-debug/apps]
  bmtool --port ... log --elf build/fw-debug/apps/test_agent.elf
  bmtool --port ... stats | fault KIND | test NAME | flash-test
"""
import argparse
import sys
import time

from . import crash as crashmod
from . import logdec
from .protocol import ERR, FI, LOG, OK, TR, Client


def main(argv=None):
    ap = argparse.ArgumentParser(prog="bmtool")
    ap.add_argument("--port", required=True, help="serial device or pyserial URL")
    ap.add_argument("--baud", type=int, default=115200)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ping")
    sub.add_parser("info")
    sub.add_parser("stats")
    c = sub.add_parser("crash")
    c.add_argument("--slot", type=lambda s: int(s, 0), default=0xFF)
    c.add_argument("--elf-dir", action="append", default=[])
    lg = sub.add_parser("log")
    lg.add_argument("--elf", required=True)
    lg.add_argument("--seconds", type=float, default=0, help="0 = until interrupted")
    f = sub.add_parser("fault")
    f.add_argument("kind", choices=sorted(FI))
    t = sub.add_parser("test")
    t.add_argument("name", choices=sorted(TR))
    args = ap.parse_args(argv)

    with Client(args.port, args.baud) as cl:
        if args.cmd == "ping":
            t0 = time.monotonic()
            ok = cl.ping()
            print(f"ping {'ok' if ok else 'FAILED'} {1000 * (time.monotonic() - t0):.1f} ms")
            return 0 if ok else 1
        if args.cmd == "info":
            for k, v in cl.info().items():
                print(f"{k:14s} {v if not isinstance(v, int) or k.endswith('count') else v}")
            return 0
        if args.cmd == "stats":
            st, blocks = cl.stats()
            names = {1: "uart", 2: "proto", 3: "log", 4: "diag"}
            for bid, vals in blocks.items():
                print(f"{names.get(bid, bid)}: {vals}")
            return 0 if st == OK else 1
        if args.cmd == "crash":
            st, data = cl.get_crash(args.slot)
            if st != OK:
                print(f"no record: {ERR.get(st, st)}")
                return 1
            rec = crashmod.parse(data)
            elf = crashmod.find_elf(rec["build_id"], args.elf_dir) if args.elf_dir else None
            print(crashmod.format_record(rec, elf))
            return 0
        if args.cmd == "log":
            info = cl.info()
            dec = logdec.Decoder(args.elf, info["build_id"])
            end = time.monotonic() + args.seconds if args.seconds else None
            while end is None or time.monotonic() < end:
                try:
                    fr = cl.unsolicited.get(timeout=0.2)
                except Exception:
                    continue
                if fr.type == LOG:
                    print(dec.decode(fr.body))
            return 0
        if args.cmd == "fault":
            st, _ = cl.fault(args.kind)
            print(ERR.get(st, st))
            return 0
        if args.cmd == "test":
            st, body = cl.test_run(args.name)
            print(ERR.get(st, st), body.hex())
            return 0 if st == OK else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
