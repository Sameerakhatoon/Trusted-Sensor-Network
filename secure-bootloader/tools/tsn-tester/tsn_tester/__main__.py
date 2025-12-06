# SPDX-License-Identifier: Apache-2.0
"""tsn-tester command line.

  python -m tsn_tester --tcp localhost:3456 state
  python -m tsn_tester --serial /dev/ttyUSB0 update --slot B --image app_B.tsn
  python -m tsn_tester --can can0 --node 1 dids
"""

from __future__ import annotations

import argparse
from pathlib import Path

from .client import UdsClient
from .links import CanLink, UartLink


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--tcp", help="host:port of a Renode server socket terminal")
    g.add_argument("--serial", help="serial port (CP2102)")
    g.add_argument("--can", help="SocketCAN interface")
    ap.add_argument("--node", type=int, default=1, help="node number 1 to 8")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("state")
    sub.add_parser("dids")
    u = sub.add_parser("update")
    u.add_argument("--slot", required=True, choices=["A", "B", "golden"])
    u.add_argument("--image", required=True, type=Path)
    a = ap.parse_args()
    if a.tcp:
        host, port = a.tcp.rsplit(":", 1)
        link = UartLink.tcp(host, int(port))
    elif a.serial:
        link = UartLink.serial(a.serial)
    else:
        link = CanLink(a.can, a.node - 1)
    c = UdsClient(link)
    if a.cmd == "state":
        print(c.boot_state())
    elif a.cmd == "dids":
        for did in (0xF180, 0xF181, 0xF186, 0xF18C, 0xF191, 0xFD00, 0xFD02, 0xFD10):
            print(f"{did:04X}: {c.read_did(did).hex()}")
    else:
        reason = c.update(a.slot, a.image.read_bytes())
        print(f"0xFF01 reason 0x{reason:02x}")
        return 0 if reason == 0 else 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
