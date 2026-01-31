#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Regenerate the line-oriented test vectors that the C unit tests read.

Inputs (committed or downloaded once):
  --rfc8032 PATH     the RFC 8032 text, for the section 7.1 Ed25519 vectors
  test/vectors/wycheproof/ed25519_test.json (committed, C2SP Wycheproof)

Outputs (committed, so the C build never needs Python):
  test/vectors/ed25519_rfc8032.txt     sk pk msg sig, one vector per line
  test/vectors/ed25519_wycheproof.txt  tcId result pk msg sig
  test/vectors/crc32.json, crc32.txt   inputs and zlib.crc32 values

Each RFC vector is re-derived with the 'cryptography' package before it is
written, so a parsing slip cannot produce a wrong expected value.
"""

from __future__ import annotations

import argparse
import json
import random
import re
import zlib
from pathlib import Path

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

ROOT = Path(__file__).resolve().parents[2]
VEC = ROOT / "test" / "vectors"


def hexlines(block: str) -> bytes:
    """Concatenate the lines of block that are pure hex digits."""
    out = ""
    for ln in block.split("\n"):
        ln = ln.strip()
        if ln and re.fullmatch(r"[0-9a-f]+", ln):
            out += ln
    return bytes.fromhex(out)


def rfc8032_vectors(text: str) -> list[tuple[bytes, bytes, bytes, bytes]]:
    sect = text.split("7.1.  Test Vectors for Ed25519\n", 2)[-1]
    sect = sect.split("7.2.  Test Vectors for Ed25519ctx", 1)[0]
    # Drop page footers and headers, which contain hex-looking letters.
    lines = sect.splitlines()
    keep = [ln for ln in lines if "Josefsson" not in ln and "RFC 8032" not in ln]
    sect = chr(10).join(ln.replace(chr(12), "") for ln in keep)
    blocks = re.split(r"-----TEST [^\n]*\n", sect)[1:]
    out = []
    for b in blocks:
        def field(name: str, nxt: str, b: str = b) -> bytes:
            m = re.search(name + r"[^\n]*:\n(.*?)\n\s*" + nxt, b, re.S)
            assert m, name
            return hexlines(m.group(1))

        sk = field("SECRET KEY", "PUBLIC KEY")
        pk = field("PUBLIC KEY", "MESSAGE")
        msg = field(r"MESSAGE \(length", "SIGNATURE")
        sig_m = re.search(r"SIGNATURE:\n(.*)", b, re.S)
        assert sig_m
        sig = hexlines(sig_m.group(1))[:64]
        key = Ed25519PrivateKey.from_private_bytes(sk)
        derived_pk = key.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)
        assert derived_pk == pk, "public key mismatch"
        assert key.sign(msg) == sig, "signature mismatch"
        out.append((sk, pk, msg, sig))
    return out


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rfc8032", type=Path, help="path to rfc8032.txt")
    args = ap.parse_args()

    if args.rfc8032:
        vecs = rfc8032_vectors(args.rfc8032.read_text())
        with open(VEC / "ed25519_rfc8032.txt", "w") as f:
            f.write("# RFC 8032 section 7.1: sk pk msg sig (msg '-' when empty)\n")
            for sk, pk, msg, sig in vecs:
                f.write(f"{sk.hex()} {pk.hex()} {msg.hex() or '-'} {sig.hex()}\n")
        print(f"rfc8032: {len(vecs)} vectors")

    wp = json.loads((VEC / "wycheproof" / "ed25519_test.json").read_text())
    n = 0
    with open(VEC / "ed25519_wycheproof.txt", "w") as f:
        f.write("# Wycheproof ed25519_test.json: tcId valid|invalid pk msg sig ('-' when empty)\n")
        for group in wp["testGroups"]:
            pk = group["publicKey"]["pk"]
            for t in group["tests"]:
                res = "valid" if t["result"] == "valid" else "invalid"
                f.write(f"{t['tcId']} {res} {pk} {t['msg'] or '-'} {t['sig'] or '-'}\n")
                n += 1
    print(f"wycheproof: {n} vectors")

    rng = random.Random(0x7E5)
    inputs = [b"", b"a", b"123456789", b"The quick brown fox jumps over the lazy dog"]
    inputs += [bytes(rng.randrange(256) for _ in range(rng.randrange(1, 300))) for _ in range(60)]
    inputs += [b"\x00" * 64, b"\xff" * 64]
    rows = [{"data": d.hex(), "crc32": zlib.crc32(d)} for d in inputs]
    (VEC / "crc32.json").write_text(json.dumps(rows, indent=1) + "\n")
    with open(VEC / "crc32.txt", "w") as f:
        f.write("# data crc32 (zlib), data '-' when empty\n")
        for r in rows:
            f.write(f"{r['data'] or '-'} {r['crc32']:08x}\n")
    print(f"crc32: {len(rows)} vectors")


if __name__ == "__main__":
    main()
