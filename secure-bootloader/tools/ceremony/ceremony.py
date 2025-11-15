#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Root key ceremony script (docs/key-ceremony.md, spec s6.9.5).

Run on the offline machine. It generates the three roots (each encrypted
with its own passphrase), the first image-signing key and its certificate
under root 0, writes roots.json and the C root table for the production
build, and a transcript with every fingerprint and certificate hash, ready
to be signed and committed to docs/ceremonies/.

--dry-run uses throwaway passphrases and writes everything to --out; it is
what TOOL-05 runs in CI.
"""

from __future__ import annotations

import argparse
import datetime
import getpass
import hashlib
import secrets
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tsnsign"))

from tsnsign import fmt  # noqa: E402
from tsnsign.keys import fingerprint, generate, load_signer  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--people", default="(names of the people present)")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    log = [f"TSN root key ceremony transcript, {datetime.date.today().isoformat()}",
           f"present: {a.people}", f"mode: {'DRY RUN' if a.dry_run else 'PRODUCTION'}", ""]
    pubs = []
    for i in range(3):
        pw = secrets.token_hex(16).encode() if a.dry_run else getpass.getpass(
            f"passphrase for root {i}: ").encode()
        if a.dry_run:
            (a.out / f"root{i}.pass").write_bytes(pw)
        pub = generate(a.out / f"root{i}.pem", pw, dev=False)
        pubs.append(pub)
        log.append(f"root {i}: {fingerprint(pub)}")
    pw = secrets.token_hex(16).encode() if a.dry_run else getpass.getpass(
        "passphrase for image key 1: ").encode()
    if a.dry_run:
        (a.out / "image-k1.pass").write_bytes(pw)
    ipub = generate(a.out / "image-k1.pem", pw, dev=False)
    log.append(f"image key 1: {fingerprint(ipub)}")
    root0_pw = (a.out / "root0.pass").read_bytes() if a.dry_run else getpass.getpass(
        "root 0 passphrase again: ").encode()
    root0 = load_signer(str(a.out / "root0.pem"), root0_pw)
    kc = fmt.KeyCert(0, fmt.USAGE_APP | fmt.USAGE_GOLDEN, 0, 1, fmt.BOARD_ID, ipub)
    kc.signature = root0.sign(fmt.CTX_KC + kc.tbs())
    cert = kc.encode()
    (a.out / "image-k1.kcrt").write_bytes(cert)
    log.append(f"certificate serial 1 (root 0, app|golden): sha256:{hashlib.sha256(cert).hexdigest()}")
    roots_fp = "sha256:" + hashlib.sha256(b"".join(pubs)).hexdigest()
    (a.out / "roots.json").write_text(
        '{\n  "profile": "prod",\n  "roots": [\n'
        + ",\n".join(f'    "{p.hex()}"' for p in pubs)
        + f'\n  ],\n  "fingerprint": "{roots_fp}"\n}}\n')
    log += ["", f"roots fingerprint: {roots_fp}",
            "custody: root0 sticks A and B (site 1), root1 envelope (site 2), root2 envelope (site 3)"]
    (a.out / "transcript.txt").write_text("\n".join(log) + "\n")
    print("\n".join(log))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
