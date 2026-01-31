#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate the shared image vectors in test/vectors/images/.

Every vector is a slot image signed by tsnsign with the committed dev keys
(keys/dev), plus an entry in expected.json giving the slot, the policy and
the reason code both verifiers must return. The C test test_vectors.c and
the Python test test_tsnsign.py read the same files, so the two
implementations cannot drift apart (spec s6.10.3, TOOL-02, TOOL-03).

Only valid images and mutations that the signing tool itself would never
produce are here; the C unit tests mint the rest with test keys.
"""

from __future__ import annotations

import hashlib
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "tsnsign"))

from tsnsign import fmt  # noqa: E402
from tsnsign.cli import sign_image  # noqa: E402
from tsnsign.keys import load_signer  # noqa: E402

KEYS = ROOT / "keys" / "dev"
OUT = ROOT / "test" / "vectors" / "images"


def payload(slot: str, size: int, seed: int) -> bytes:
    """A fake application: vector table (MSP, reset handler) then pseudo-code."""
    _, base, _ = fmt.SLOTS[slot]
    load = base + 0x200
    body = bytearray(hashlib.sha256(bytes([seed])).digest() * (size // 32 + 1))[:size]
    body[0:8] = struct.pack("<II", 0x2001F000, (load + 0x101) | 1)
    return b"\xff" * 0x200 + bytes(body)


def make(slot: str, ver: tuple[int, int, int, int], ctr: int, key: str = "dev-image-k1",
         cert: str = "dev-image-k1.kcrt", size: int = 3072, seed: int = 1,
         **extra: int) -> bytes:
    spec = fmt.ImageSpec(slot, ver, ctr, (fmt.BOARD_ID, 1, 255, 1024),
                         extra.get("min_key_serial"), extra.get("revoke_roots"),
                         extra.get("trial_deadline"), bytes(range(20)))
    signer = load_signer(str(KEYS / f"{key}.pem"), None)
    return sign_image(payload(slot, size, seed), slot, spec, (KEYS / cert).read_bytes(), signer)


def resign(img: bytearray, key: str = "dev-image-k1") -> bytes:
    """Recompute digest and signature after editing hashed bytes."""
    p_size = struct.unpack_from("<I", img, 8)[0]
    prot = 0x200 + p_size
    un = prot + struct.unpack_from("<H", img, prot + 2)[0]
    body = bytes(img[:un])
    signer = load_signer(str(KEYS / f"{key}.pem"), None)
    return fmt.finish(body, bytes(img[un + 44 : un + 44 + 112]), signer.sign(fmt.image_message(body)))


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    vecs: list[dict[str, object]] = []

    def add(name: str, img: bytes, slot: str, reason: fmt.Reason, **pol: object) -> None:
        (OUT / f"{name}.tsn").write_bytes(img)
        vecs.append({"file": f"{name}.tsn", "slot": slot, "reason": int(reason),
                     "reason_name": reason.name, "policy": pol})

    a = make("A", (1, 4, 0, 27), 5)
    add("valid_a", a, "A", fmt.Reason.OK)
    add("valid_b", make("B", (1, 4, 0, 27), 5), "B", fmt.Reason.OK)
    add("valid_golden", make("golden", (1, 0, 0, 1), 1, seed=9), "golden", fmt.Reason.OK)
    add("valid_r1_chain", make("A", (1, 5, 0, 1), 6, key="dev-image-k2",
                               cert="dev-image-k2-r1.kcrt", revoke_roots=1, min_key_serial=2),
        "A", fmt.Reason.OK)
    add("a_in_slot_b", a, "B", fmt.Reason.SLOT_MISMATCH)
    add("counter_low", a, "A", fmt.Reason.COUNTER_LOW, app_floor=6)
    add("counter_equal", a, "A", fmt.Reason.OK, app_floor=5)
    add("dev_in_prod", a, "A", fmt.Reason.DEV_KEY, production=True)
    add("root0_revoked", a, "A", fmt.Reason.ROOT_REVOKED, root_revoked_mask=1)
    add("key_serial_floor", a, "A", fmt.Reason.KEY_REVOKED, key_serial_floor=2)
    flip = bytearray(a)
    flip[0x300] ^= 0x01
    add("payload_bitflip", bytes(flip), "A", fmt.Reason.HASH)
    sig = bytearray(a)
    sig[-1] ^= 0x01
    add("signature_bitflip", bytes(sig), "A", fmt.Reason.IMG_SIG)
    hdr = bytearray(a)
    hdr[0] ^= 0x01
    add("bad_magic", bytes(hdr), "A", fmt.Reason.HDR_MAGIC)
    add("tail_garbage", a + b"\x00" * 4, "A", fmt.Reason.TAIL)
    g = make("golden", (1, 0, 0, 1), 1, key="dev-image-k2", cert="dev-image-k2-r1.kcrt")
    add("golden_app_only_key", g, "golden", fmt.Reason.KEY_USAGE)
    vec = bytearray(a)
    struct.pack_into("<I", vec, 0x200, 0x2001F804)  # MSP inside the boot share
    add("msp_in_boot_share", resign(vec), "A", fmt.Reason.VECTOR)
    diag = make("A", (1, 4, 0, 27), 5, key="dev-diag-d1", cert="dev-diag-d1.kcrt")
    add("diag_key_on_app", diag, "A", fmt.Reason.KEY_USAGE)

    (OUT / "expected.json").write_text(json.dumps(vecs, indent=1) + "\n")
    with open(OUT / "expected.txt", "w") as f:
        f.write("# file slot reason app_floor golden_floor key_serial_floor mask production\n")
        for v in vecs:
            p = v["policy"]
            assert isinstance(p, dict)
            f.write(f"{v['file']} {v['slot']} {v['reason']} {p.get('app_floor', 0)} "
                    f"{p.get('golden_floor', 0)} {p.get('key_serial_floor', 0)} "
                    f"{p.get('root_revoked_mask', 0)} {int(bool(p.get('production', False)))}\n")
    # Self-check with the Python verifier.
    roots = [bytes.fromhex(r) for r in json.loads((KEYS / "roots.json").read_text())["roots"]]
    for v in vecs:
        pol = fmt.Policy(roots, **v["policy"])  # type: ignore[arg-type]
        try:
            fmt.verify((OUT / str(v["file"])).read_bytes(), str(v["slot"]), pol)
            got = 0
        except fmt.VerifyError as e:
            got = int(e.reason)
        assert got == v["reason"], f"{v['file']}: python verifier gave {got:#x}"
    print(f"{len(vecs)} image vectors written to {OUT.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
