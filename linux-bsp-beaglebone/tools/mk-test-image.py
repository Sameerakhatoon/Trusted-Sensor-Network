#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Build TSN1 node images in repo 2's format, for gateway tests only.

Repo 2's signing tool (tsnsign) is not published yet, so this follows the
format as repo 2's parser and verifier define it (lib/image/image.h,
tlv.c, keycert.c, verify.c at the pinned commit in
gatewayd/third_party/PINNED). gatewayd's host tests then check these
images with repo 2's own verifier, which is the cross-check: if this
generator drifted from the format, the "good" vectors would fail.

When tsnsign is published, regenerate the vectors with it and keep this
script only for the negative cases it cannot make.

    mk-test-image.py --out DIR [--seed N]

writes, for a fixed test root key (index 0) and signing key:
    root0.pub              64 hex characters, the test root public key
    good-a.simg            valid image linked for slot A, version 1.2.0, counter 5
    good-b.simg            the same release linked for slot B
    tampered-a.simg        good-a with one payload byte flipped
    unknown-key-a.simg     signed by a certificate from a root not in root0.pub
    low-counter-a.simg     valid, security counter 2 (below a node floor of 5)
    wrong-hwid-a.simg      valid signature, HW_ID for another board
    truncated-a.simg       good-a cut inside the TLV area
    big-a.simg             payload larger than a 384 KB slot
    tlv-loop-a.simg        protected TLV length pointing past the area
"""
import argparse
import hashlib
import os
import random
import struct

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import (Ed25519PrivateKey,
                                                               Ed25519PublicKey)
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

IMG_MAGIC = 0x314E5354
HDR_SIZE = 0x200
SLOT_A, SLOT_B = 0x08020000, 0x08080000
SLOT_SIZE = 0x60000
BOARD_ID = 0x4071
KCRT_MAGIC = 0x5452434B
TLV_PROT, TLV_UNPROT = 0x7408, 0x7409
SRAM_TOP = 0x2001F800


def tlv(t, v):
    pad = (-len(v)) % 4
    return struct.pack("<HH", t, len(v)) + v + b"\0" * pad


def pub(k):
    return k.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)


def cert_body(root_index, key, serial, usage=0x01, flags=0x01, board=0xFFFF):
    body = struct.pack("<IBBBBHHI", KCRT_MAGIC, 1, root_index, usage, flags, serial, board, 0)
    body += pub(key)
    assert len(body) == 48
    return body


def keycert(root, root_index, key, serial=1, usage=0x01, flags=0x01, board=0xFFFF):
    body = cert_body(root_index, key, serial, usage, flags, board)
    return body + root.sign(b"TSN1-KC" + body)


def forged_zero_cert(key, root_index=1):
    """A certificate that names an unloaded root (so the gateway checks it
    against an all-zero key) with a forged Ed25519 signature R=identity,
    S=0. With S=0 the RFC 8032 check reduces to R + [k]A == identity, and
    for the order-4 all-zero A that holds whenever the challenge k is a
    multiple of 4: about one certificate in four. The serial is searched
    until OpenSSL accepts the forgery, so the committed vector is one that
    the pre-fix gateway would have verified."""
    zero = Ed25519PublicKey.from_public_bytes(b"\x00" * 32)
    sig = bytes([1]) + bytes(31) + bytes(32)   # R = (0,1) encoded, S = 0
    for serial in range(1, 1 << 16):
        body = cert_body(root_index, key, serial)
        try:
            zero.verify(sig, b"TSN1-KC" + body)
            return body + sig
        except InvalidSignature:
            continue
    raise SystemExit("no forged serial found")


def image(slot, key, cert, version=(1, 2, 0), build=7, counter=5, board=BOARD_ID,
          rev=(0, 0xFFFF), flash_kb=1024, payload_len=4096, dev=True):
    slot_base = SLOT_A if slot == 0 else SLOT_B
    load = slot_base + HDR_SIZE
    payload = bytearray(random.Random(payload_len * 31 + slot * 7 + counter).randbytes(payload_len))
    # vector table: initial MSP, then the reset handler (Thumb bit set)
    struct.pack_into("<II", payload, 0, SRAM_TOP, load + 0x101)
    prot = tlv(0x0101, struct.pack("<BBHI", version[0], version[1], version[2], build))
    prot += tlv(0x0102, struct.pack("<I", counter))
    prot += tlv(0x0103, struct.pack("<HHHH", board, rev[0], rev[1], flash_kb))
    prot = struct.pack("<HH", TLV_PROT, 4 + len(prot)) + prot
    hdr = struct.pack("<IHHIIHBBIII", IMG_MAGIC, 1, HDR_SIZE, payload_len, load, len(prot),
                      0x01, slot, 0x00000001 if dev else 0, 0, 0)
    assert len(hdr) == 32
    head = hdr + b"\xff" * (HDR_SIZE - len(hdr))
    signed = head + bytes(payload) + prot
    digest = hashlib.sha256(signed).digest()
    sig = key.sign(b"TSN1-IMG" + digest)
    un = tlv(0x0201, digest) + tlv(0x0202, cert) + tlv(0x0203, sig)
    un = struct.pack("<HH", TLV_UNPROT, 4 + len(un)) + un
    assert len(un) == 224
    return signed + un


def det_key(seed, label):
    return Ed25519PrivateKey.from_private_bytes(hashlib.sha256(
        b"gw-test-%d-%s" % (seed, label.encode())).digest())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    root = det_key(a.seed, "root0")
    other_root = det_key(a.seed, "rogue-root")
    sk = det_key(a.seed, "signing")
    cert = keycert(root, 0, sk)
    rogue_cert = keycert(other_root, 0, sk)

    def w(name, data):
        with open(os.path.join(a.out, name), "wb") as fh:
            fh.write(data)

    with open(os.path.join(a.out, "root0.pub"), "w") as fh:
        fh.write(pub(root).hex() + "\n")
    good_a = image(0, sk, cert)
    w("good-a.simg", good_a)
    w("good-b.simg", image(1, sk, cert))
    t = bytearray(good_a)
    t[HDR_SIZE + 100] ^= 0x01
    w("tampered-a.simg", bytes(t))
    w("unknown-key-a.simg", image(0, sk, rogue_cert))
    w("low-counter-a.simg", image(0, sk, cert, counter=2))
    w("wrong-hwid-a.simg", image(0, sk, cert, board=0x1234))
    w("truncated-a.simg", good_a[:-100])
    w("big-a.simg", image(0, sk, cert, payload_len=SLOT_SIZE))
    t = bytearray(good_a)
    prot_off = HDR_SIZE + 4096
    struct.pack_into("<H", t, prot_off + 4 + 2, 0x7FF0)   # first TLV's length
    w("tlv-loop-a.simg", bytes(t))
    # a second release for update tests: version 1.3.0, counter 6
    w("v130-a.simg", image(0, sk, cert, version=(1, 3, 0), counter=6))
    w("v130-b.simg", image(1, sk, cert, version=(1, 3, 0), counter=6))
    # GW-IMG-05 absent-root cases. root0.pub is the only root the test
    # keyset loads, so roots 1 and 2 are absent. missing-root names root 1
    # with an honest rogue signature (the pre-fix gateway reached the
    # signature check and failed it as RSN_CERT_SIG); forged-zero names
    # root 1 with the R=identity, S=0 forgery that the pre-fix gateway
    # accepted against the all-zero key. The fix rejects both as
    # RSN_ROOT_REVOKED before any signature check.
    w("missing-root-a.simg", image(0, sk, keycert(other_root, 1, sk)))
    w("forged-zero-a.simg", image(0, sk, forged_zero_cert(sk)))


if __name__ == "__main__":
    main()
