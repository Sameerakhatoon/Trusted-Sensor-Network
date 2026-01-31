#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Root key ceremony script (docs/key-ceremony.md, spec s6.9.5).

Run on the offline machine. It follows the document's steps 2 to 5:

  2. generates root 0, root 1 and root 2, each private key encrypted with its
     own passphrase;
  3. prints each root's fingerprint and the table fingerprint;
  4. generates and certifies, under root 0, the first image key (APP and
     GOLDEN, serial 1) and the first DIAG key (DIAG, serial 9), and checks
     both certificates against root 0's public key before going on;
  5. writes roots.json and root_keys_prod.c from the three root PUBLIC keys
     only, and a transcript with every fingerprint and certificate hash.

Everything goes to --out, which must lie outside this repository: private
keys never enter it. Only roots.json, root_keys_prod.c, the two .kcrt files
and the signed transcript are carried out of the room and committed
(lib/keys/root_keys_prod.c, docs/ceremonies/).

--dry-run uses throwaway passphrases (written next to the keys so a test can
use them) and is what TOOL-05 runs, in a temporary directory.
"""

from __future__ import annotations

import argparse
import datetime
import getpass
import hashlib
import json
import secrets
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "tsnsign"))

from tsnsign import fmt  # noqa: E402
from tsnsign.cli import root_table_c, roots_fingerprint  # noqa: E402
from tsnsign.keys import fingerprint, generate, load_signer  # noqa: E402

# Certified keys made at the ceremony: (file stem, usage, serial, what).
CERTIFIED = (
    ("image-k1", fmt.USAGE_APP | fmt.USAGE_GOLDEN, 1, "image key 1 (app|golden)"),
    ("diag-d1", fmt.USAGE_DIAG, 9, "DIAG key 1 (UDS SecurityAccess)"),
)


def passphrase(out: Path, name: str, dry: bool, prompt: str) -> bytes:
    if dry:
        pw = secrets.token_hex(16).encode()
        (out / f"{name}.pass").write_bytes(pw)
        return pw
    return getpass.getpass(prompt).encode()


def inside_repo(p: Path) -> bool:
    try:
        p.resolve().relative_to(REPO)
    except ValueError:
        return False
    return True


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", type=Path, required=True, help="output media, outside the repository")
    ap.add_argument("--people", default="(names of the people present)")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    if inside_repo(a.out):
        print(f"ceremony: --out {a.out} is inside the repository; private keys never go there",
              file=sys.stderr)
        return 2
    a.out.mkdir(parents=True, exist_ok=True)
    log = [f"TSN root key ceremony transcript, {datetime.date.today().isoformat()}",
           f"present: {a.people}", f"mode: {'DRY RUN' if a.dry_run else 'PRODUCTION'}", ""]

    # Steps 2 and 3: the roots.
    pubs = []
    for i in range(3):
        pw = passphrase(a.out, f"root{i}", a.dry_run, f"passphrase for root {i}: ")
        pub = generate(a.out / f"root{i}.pem", pw, dev=False)
        pubs.append(pub)
        log.append(f"root {i}: {fingerprint(pub)}")
    roots_fp = roots_fingerprint(pubs)
    log.append(f"roots fingerprint: {roots_fp}")
    log.append("")

    # Step 4: the first certified keys, signed by root 0 and checked against it.
    root0_pw = ((a.out / "root0.pass").read_bytes() if a.dry_run
                else getpass.getpass("root 0 passphrase again: ").encode())
    root0 = load_signer(str(a.out / "root0.pem"), root0_pw)
    if root0.public_key() != pubs[0]:
        print("ceremony: root 0 key file does not match its public key", file=sys.stderr)
        return 3
    for stem, usage, serial, what in CERTIFIED:
        pw = passphrase(a.out, stem, a.dry_run, f"passphrase for {what}: ")
        kpub = generate(a.out / f"{stem}.pem", pw, dev=False)
        kc = fmt.KeyCert(0, usage, 0, serial, fmt.BOARD_ID, kpub)
        kc.signature = root0.sign(fmt.CTX_KC + kc.tbs())
        cert = kc.encode()
        back = fmt.KeyCert.decode(cert)
        if not (back.format_ok() and fmt.ed25519_ok(pubs[0], back.signature, fmt.CTX_KC + back.tbs())):
            print(f"ceremony: the certificate for {what} does not verify under root 0", file=sys.stderr)
            return 3
        (a.out / f"{stem}.kcrt").write_bytes(cert)
        log.append(f"{what}: {fingerprint(kpub)}")
        log.append(f"certificate serial {serial} (root 0): sha256:{hashlib.sha256(cert).hexdigest()}")

    # Step 5: public outputs only.
    doc = {"profile": "prod", "roots": [p.hex() for p in pubs], "fingerprint": roots_fp}
    (a.out / "roots.json").write_text(json.dumps(doc, indent=2) + "\n")
    table = root_table_c(pubs, "prod", "tools/ceremony/ceremony.py from roots.json")
    (a.out / "root_keys_prod.c").write_text(table)
    log += ["", f"root_keys_prod.c: sha256:{hashlib.sha256(table.encode()).hexdigest()}",
            "custody: root0 sticks A and B (site 1), root1 envelope (site 2), root2 envelope (site 3)",
            "carried out: roots.json, root_keys_prod.c, image-k1.kcrt, diag-d1.kcrt, this transcript"]
    (a.out / "transcript.txt").write_text("\n".join(log) + "\n")
    print("\n".join(log))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
