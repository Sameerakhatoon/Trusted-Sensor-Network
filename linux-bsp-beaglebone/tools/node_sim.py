#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Simulated sensor nodes for gateway tests (T-QEMU-08 to T-QEMU-10).

Speaks the node side of the contracts: repo 3's telemetry frames with the
E2E counter and CRC-8, and a UDS server on kernel ISO-TP sockets that
behaves like repo 3's application update path (and like repo 2's
bootloader with --bootloader). Python standard library only, so it runs
inside the gateway's QEMU guest (Python's socket module has AF_CAN and
CAN_ISOTP) as well as on a host with vcan.

    node_sim.py --iface can1 --nodes 1,2 [--nrc 36:73:1] [--erase-78 4]
                [--drop-block 5] [--confirm-after 5] [--rollback]

Faults for T-QEMU-10:
    --nrc SID:NRC[:COUNT]   answer service SID with NRC (COUNT times, default 1)
    --erase-78 N            N x 7F 31 78, 1.5 s apart, before the erase reply
                            (each 128 KB sector stalls the F407 1 to 2 s)
    --drop-block K          program 0x36 block K but lose its reply once
    --silent-after K        stop answering after K requests (a node reset)
    --rollback              the new image fails its trial: back to the old slot
The real Renode nodes of repos 2 and 3 replace this in the whole-system
emulation; the gateway cannot tell the difference, which is the point.
"""
import argparse
import hashlib
import socket
import struct
import sys
import threading
import time
import zlib

SOL_CAN_ISOTP = 106          # SOL_CAN_BASE + CAN_ISOTP
CAN_ISOTP_OPTS = 1
CAN_ISOTP_RECV_FC = 2
TX_PADDING, RX_PADDING, CHK_PAD_LEN = 0x04, 0x08, 0x10
SLOT_BASE = (0x08020000, 0x08080000)
SLOT_SIZE = 0x60000


def crc8(data):
    crc = 0xFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1D) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc ^ 0xFF


def seal(can_id, body6, counter, status=0):
    d = bytearray(body6.ljust(6, b"\0"))
    d.append(((status & 0xF) << 4) | (counter & 0xF))
    d.append(crc8(bytes([(can_id >> 8) & 7, can_id & 0xFF]) + bytes(d)))
    return bytes(d)


class Node:
    def __init__(self, n, args):
        self.n = n
        self.args = args
        self.mode = 0
        self.running = 0                  # slot A
        self.version = [0x01020000, 0xFFFFFFFF, 0xFFFFFFFF]
        self.floor = 5
        self.flags = 0x00
        # repo 2 boot state (v0.2.1): slot states A, B, golden; the active
        # slot; a confirm request is recorded and committed at the next boot
        self.state = [0xA5, 0xFF, 0xFF]     # CONFIRMED, EMPTY, EMPTY
        self.active = 0
        self.confirm_req = False
        self.checked = False                # the received image passed 0xFF01
        self.crash_read = False
        self.vanished = False
        self.trial_since = None
        self.down_until = 0.0
        self.counters = {}
        self.flash = bytearray()
        self.expect = 0
        self.last_bsc = None
        self.target = 1
        self.requests = 0
        self.nrc = dict(args.nrc)
        self.erase_78 = args.erase_78
        self.drop_block = args.drop_block
        self.blocks = 0
        self.lock = threading.Lock()
        # quiet mode (repo 3 RoutineControl 0xFF02): one NODE_STATUS with
        # node_state 8, then silence until the timeout or any foreign frame
        self.quiet = False
        self.quiet_pending = None          # timeout (s) once accepted
        self.quiet_until = None
        self.last_wake = 0                 # 1 CAN, 3 timeout
        self.own_ids = {0x100 + n, 0x180 + n, 0x200 + n, 0x7E8 + n - 1}

    def wake(self, cause):
        if self.quiet:
            self.quiet = False
            self.quiet_until = None
            self.last_wake = cause
            print("node %d: awake (%s)" % (self.n, "CAN" if cause == 1 else "timeout"), flush=True)

    # ---- telemetry --------------------------------------------------------
    def frames(self):
        if time.monotonic() < self.down_until:
            return []
        if self.quiet and self.quiet_until and time.monotonic() >= self.quiet_until:
            self.wake(3)
        if self.quiet:
            return []
        out = []
        state = 2 if self.flags & 0x20 else 1
        if self.quiet_pending is not None:
            state = 8                      # QUIET: the last frame before silence
            self.quiet = True
            t = self.quiet_pending
            self.quiet_until = time.monotonic() + t if t else None
            self.quiet_pending = None
            print("node %d: quiet (timeout %d s)" % (self.n, t), flush=True)
        self.tick_trial()
        trial = bool(self.flags & 0x20)
        b1 = (self.running & 1) | (0x02 if trial else 0) | \
             (0x04 if (not trial or self.confirm_req) else 0)
        for base, body in ((0x200, bytes([state, b1, 1, 0, 0, 0])),
                           # humidity all ones = "not available" (--env-na)
                           (0x180, struct.pack("<hHH", 2345,
                                               0xFFFF if self.args.env_na else 4512, 50650)),
                           (0x100, struct.pack("<hhh", 12, -8, 1003))):
            cid = base + self.n
            c = self.counters.get(cid, 0)
            self.counters[cid] = (c + 1) & 0xF
            out.append((cid, seal(cid, body, c)))
        return out

    def tick_trial(self):
        """The trial image's health check: after --confirm-after seconds it
        asks to be confirmed (repo 2 bs_confirm_current: a request, committed
        by the bootloader at the next boot), or with --rollback it fails and
        the node returns to the old slot."""
        if not self.trial_since or self.confirm_req:
            return
        if time.monotonic() - self.trial_since <= self.args.confirm_after:
            return
        if self.args.rollback:
            self.state[self.running] = 0x00          # BAD
            self.running = self.active
            self.flags &= ~0x60
            self.trial_since = None
        else:
            self.confirm_req = True
            self.flags |= 0x40                       # v0.2.1: FD00 byte 27 bit 6

    def fd23(self):
        """DID 0xFD23 in repo 3's layout 2 (whole 416-byte record) or the
        older layout 1 (first 124 bytes), or <version> <flags> 00 00 with no
        record (--crash-layout 0)."""
        layout = self.args.crash_layout
        if layout == 0:
            return bytes([2, 0x02 if self.crash_read else 0x00, 0, 0])
        rec = bytearray(416)
        struct.pack_into("<HH", rec, 24, 3, 0)                  # BusFault
        struct.pack_into("<8I", rec, 64, 1, 2, 3, 4, 12, 0x08021235, 0x0802A1F0, 0x21000000)
        struct.pack_into("<7I", rec, 96, 0x8200, 0, 0, 0x20030000, 0, 0, 0)
        rec[136:146] = b"uds_server"
        rec[148], rec[149], rec[150], rec[151] = 7, 4, 0, ord("R")
        struct.pack_into("<IH", rec, 152, 0x20001000, 256)
        base = bytes(rec) if layout == 2 else bytes(rec[:124])
        flags = 0x01 | (0x02 if self.crash_read else 0)
        self.crash_read = True
        ext = b"RX\x01" + bytes(125)
        return struct.pack("<BBH", layout, flags, len(base)) + base + ext

    # ---- UDS server --------------------------------------------------------
    def fd00(self):
        self.tick_trial()
        r = bytearray(32)
        r[0] = self.mode
        r[1] = self.active
        r[2] = self.running
        r[3:6] = bytes(self.state)
        struct.pack_into(">III", r, 8, *self.version)
        struct.pack_into(">I", r, 20, self.floor)
        r[27] = self.flags
        return bytes(r)

    def handle(self, q, send):
        """q: request PDU; send(bytes) transmits one response PDU."""
        self.requests += 1
        if self.args.silent_after and self.requests > self.args.silent_after:
            return
        if time.monotonic() < self.down_until:
            return                         # rebooting
        if self.quiet:
            return                         # asleep: the waking frame is lost
        sid = q[0]
        if sid == 0x3E:
            return                         # 3E 80: suppressed
        if sid in self.nrc and self.nrc[sid][1] != 0:
            nrc, count = self.nrc[sid]
            self.nrc[sid] = (nrc, count - 1)
            send(bytes([0x7F, sid, nrc]))
            return
        if sid == 0x22:
            did = (q[1] << 8) | q[2]
            if did == 0xFD10:
                send(bytes([0x62, 0xFD, 0x10, self.mode]))
            elif did == 0xFD00:
                send(bytes([0x62, 0xFD, 0x00]) + self.fd00())
            elif did == 0xFD23:
                send(bytes([0x62, 0xFD, 0x23]) + self.fd23())
            else:
                send(bytes([0x7F, 0x22, 0x31]))
        elif sid == 0x10:
            if self.args.bootloader and q[1] == 0x02:
                self.mode = 2
            send(bytes([0x50, q[1], 0x00, 0x32, 0x01, 0xF4]))
        elif sid == 0x31 and q[1] == 0x01 and q[2:4] == b"\xff\x02" and len(q) >= 6:
            self.quiet_pending = (q[4] << 8) | q[5]
            send(bytes([0x71, 0x01, 0xFF, 0x02, 0x00]))
        elif sid == 0x31 and q[1] == 0x03 and q[2:4] == b"\xff\x02":
            send(bytes([0x71, 0x03, 0xFF, 0x02, 0x00, self.last_wake, 0, 0]))
        elif sid == 0x31 and q[2:4] == b"\xff\x00":
            self.target = self.running ^ 1
            for _ in range(self.erase_78):
                send(bytes([0x7F, 0x31, 0x78]))
                time.sleep(1.5)
            self.erase_78 = 0
            self.flash = bytearray()
            self.checked = False
            self.state[self.target] = 0xFF            # EMPTY
            send(bytes([0x71, 0x01, 0xFF, 0x00, 0x00]))
        elif sid == 0x34:
            addr, size = struct.unpack(">II", q[3:11])
            if addr != SLOT_BASE[self.target] or size > SLOT_SIZE:
                send(bytes([0x7F, 0x34, 0x31]))
                return
            self.expect = size
            self.last_bsc = None
            send(bytes([0x74, 0x20, 0x08, 0x02]))
        elif sid == 0x36:
            bsc = q[1]
            if bsc == self.last_bsc:
                send(bytes([0x76, bsc]))   # repeated last block: ack only
                return
            self.flash += q[2:]
            self.last_bsc = bsc
            self.blocks += 1
            if self.drop_block and self.blocks == self.drop_block:
                self.drop_block = 0
                return                      # programmed, reply lost
            send(bytes([0x76, bsc]))
            if self.args.vanish_after_blocks and self.blocks == self.args.vanish_after_blocks:
                self.vanished = True        # serve() closes the socket
        elif sid == 0x37:
            if len(self.flash) != self.expect:
                send(bytes([0x7F, 0x37, 0x24]))
            elif self.args.bootloader:
                send(bytes([0x77]) + struct.pack(">I", zlib.crc32(self.flash)))
            else:
                send(bytes([0x77]))
        elif sid == 0x31 and q[2:4] == b"\xff\x01":
            img = bytes(self.flash)
            ok = len(img) > 0x20 and img[:4] == b"TSN1" and img[0x13] == self.target
            if ok:
                self.image_sha = hashlib.sha256(img).hexdigest()
                print("node %d: image for slot %c received, sha256 %s" %
                      (self.n, "AB"[self.target], self.image_sha[:16]), flush=True)
            if ok:
                self.checked = True
                self.state[self.target] = 0x5A        # PENDING
            send(bytes([0x71, 0x01, 0xFF, 0x01, 0x00 if ok else 0x03]))
        elif sid == 0x11:
            send(bytes([0x51, q[1]]))
            if self.confirm_req:
                # the bootloader commits the requested confirmation
                self.state[self.running] = 0xA5
                self.active = self.running
                self.flags &= ~0x60
                self.confirm_req = False
                self.trial_since = None
            elif self.checked:
                # boot the new slot as a trial
                self.running = self.target
                self.version[self.target] = self.parse_version(bytes(self.flash))
                self.state[self.target] = 0x3C        # TRIAL
                self.flags |= 0x20
                self.trial_since = time.monotonic()
                self.checked = False
                self.flash = bytearray()
            self.mode = 0
            self.down_until = time.monotonic() + 1.0   # reboot: silent for 1 s
        else:
            send(bytes([0x7F, sid, 0x11]))

    @staticmethod
    def parse_version(img):
        """SEMVER TLV from the protected area: packed major<<24|minor<<16|patch."""
        payload = struct.unpack_from("<I", img, 8)[0]
        off = 0x200 + payload + 4
        end = 0x200 + payload + struct.unpack_from("<H", img, 0x200 + payload + 2)[0]
        while off + 4 <= end:
            t, ln = struct.unpack_from("<HH", img, off)
            if t == 0x0101:
                ma, mi, pa = struct.unpack_from("<BBH", img, off + 4)
                return (ma << 24) | (mi << 16) | pa
            off += 4 + ((ln + 3) & ~3)
        return 0


def isotp_socket(iface, node):
    s = socket.socket(socket.AF_CAN, socket.SOCK_DGRAM, socket.CAN_ISOTP)
    s.setsockopt(SOL_CAN_ISOTP, CAN_ISOTP_OPTS,
                 struct.pack("=IIBBBB", TX_PADDING | RX_PADDING | CHK_PAD_LEN, 0, 0,
                             0xCC, 0xCC, 0))
    # the node as receiver: block size 8, STmin 1 ms (repo 3 contract)
    s.setsockopt(SOL_CAN_ISOTP, CAN_ISOTP_RECV_FC, struct.pack("=BBB", 8, 1, 0))
    # Python's ISO-TP address tuple is (interface, rx_id, tx_id)
    s.bind((iface, 0x7E0 + node - 1, 0x7E8 + node - 1))
    return s


def parse_nrc(spec):
    out = {}
    for item in spec or []:
        parts = [int(x, 16) for x in item.split(":")]
        out[parts[0]] = (parts[1], parts[2] if len(parts) > 2 else 1)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--iface", default="can1")
    ap.add_argument("--nodes", default="1")
    ap.add_argument("--nrc", action="append")
    ap.add_argument("--erase-78", type=int, default=0)
    ap.add_argument("--drop-block", type=int, default=0)
    ap.add_argument("--silent-after", type=int, default=0)
    ap.add_argument("--confirm-after", type=float, default=5.0)
    ap.add_argument("--rollback", action="store_true")
    ap.add_argument("--bootloader", action="store_true")
    ap.add_argument("--no-telemetry", action="store_true")
    ap.add_argument("--duration", type=float, default=0)
    ap.add_argument("--env-na", action="store_true",
                    help="send ENV humidity as all ones (not available)")
    ap.add_argument("--vanish-after-blocks", type=int, default=0,
                    help="close the ISO-TP socket after acknowledging this many blocks: the next block gets no flow control")
    ap.add_argument("--crash-layout", type=int, choices=(0, 1, 2), default=0,
                    help="DID 0xFD23: 0 no record, 1 or 2 (repo 3 layouts)")
    args = ap.parse_args()
    args.nrc = parse_nrc(args.nrc)
    nodes = {int(n): Node(int(n), args) for n in args.nodes.split(",")}

    raw = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
    raw.bind((args.iface,))
    socks = {}
    for n, node in nodes.items():
        s = isotp_socket(args.iface, n)
        socks[s.fileno()] = (s, node)

    def serve(s, node):
        while True:
            q = s.recv(4096)
            if q:
                with node.lock:
                    node.handle(q, s.send)
                if node.vanished:
                    s.close()               # no more flow control for this node
                    print("node %d: vanished" % node.n, flush=True)
                    return

    for s, node in socks.values():
        threading.Thread(target=serve, args=(s, node), daemon=True).start()

    def watch():
        # the wake edge: any frame a node did not send itself wakes it
        while True:
            cid = struct.unpack("=I", raw.recv(16)[:4])[0] & 0x1FFFFFFF
            for node in nodes.values():
                if node.quiet and cid not in node.own_ids:
                    with node.lock:
                        node.wake(1)

    threading.Thread(target=watch, daemon=True).start()
    print("node_sim: nodes %s on %s" % (sorted(nodes), args.iface), flush=True)
    start = time.monotonic()
    while not args.duration or time.monotonic() - start < args.duration:
        if not args.no_telemetry:
            for node in nodes.values():
                for cid, data in node.frames():
                    raw.send(struct.pack("=IB3x8s", cid, 8, data))
        time.sleep(1.0)


if __name__ == "__main__":
    sys.exit(main())
