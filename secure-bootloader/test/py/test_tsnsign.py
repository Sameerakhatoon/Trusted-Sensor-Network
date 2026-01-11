# SPDX-License-Identifier: Apache-2.0
"""tsnsign tests.

TOOL-01 keygen, cert, sign, inspect round trip (SB-TOOL-01, -02, -04, -05)
TOOL-02 differential: Python-signed images verified by the host build of
        lib/image; every single-byte mutation gets the same verdict from
        both verifiers (hypothesis) (SB-TOOL-03, SB-IMG-05, SB-CRY-04)
TOOL-03 layout matches spec s6.7 byte for byte; shared vectors agree
        (SB-TOOL-02, SB-CTR-01, SB-IMG-01, -02)
TOOL-04 PKCS#11 signing against SoftHSM2 (SB-TOOL-06)
TOOL-05 key ceremony dry run (SB-TOOL-01)
TOOL-06 signing log and exit codes (SB-TOOL-07, -08)
"""

from __future__ import annotations

import ctypes
import json
import shutil
import struct
import subprocess
import tarfile
from pathlib import Path

import pytest
from conftest import KEYS, ROOT, VEC, have, tsnsign
from hypothesis import HealthCheck, given, settings
from hypothesis import strategies as st
from tsnsign import edmath, fmt

SLOT_CODE = {"A": 0, "B": 1, "golden": 2}


def raw_input(tmp: Path, slot: str, size: int = 4096) -> Path:
    _, base, _ = fmt.SLOTS[slot]
    load = base + 0x200
    body = bytearray((i * 37 + 11) & 0xFF for i in range(size))
    body[0:8] = struct.pack("<II", 0x2001F000, (load + 0x41) | 1)
    p = tmp / f"app_{slot}.bin"
    p.write_bytes(b"\xff" * 0x200 + bytes(body))
    return p


def sign(tmp: Path, slot: str, ver: str = "1.4.0+27", ctr: int = 5, extra: tuple[str, ...] = (),
         inp: Path | None = None) -> Path:
    inp = inp or raw_input(tmp, slot)
    out = tmp / f"app_{slot}.tsn"
    r = tsnsign("sign", "--key", str(KEYS / "dev-image-k1.pem"), "--cert",
                str(KEYS / "dev-image-k1.kcrt"), "--slot", slot, "--version", ver, "--counter",
                str(ctr), "--in", str(inp), "--out", str(out), "--log",
                str(tmp / "signing-log.jsonl"), *extra)
    assert r.returncode == 0, r.stderr
    return out


def c_verify(hostlib: ctypes.CDLL, roots: list[bytes], img: bytes, slot: str, floor: int = 0,
             prod: bool = False, install: bool = True) -> int:
    dg = ctypes.create_string_buffer(32)
    return int(hostlib.tsn_host_verify(img, len(img), SLOT_CODE[slot], b"".join(roots), floor, 0,
                                       0, 0, int(prod), int(install), dg))


def py_verify(roots: list[bytes], img: bytes, slot: str, floor: int = 0, prod: bool = False,
              install: bool = True) -> int:
    try:
        fmt.verify(img, slot, fmt.Policy(roots, app_floor=floor, production=prod), install)
        return 0
    except fmt.VerifyError as e:
        return int(e.reason)


# ---- TOOL-01 ------------------------------------------------------------------


def test_tool01_round_trip(tmp_path: Path, roots: list[bytes]) -> None:
    for name in ("r0", "r1", "r2", "k"):
        r = tsnsign("keygen", "--type", "root" if name != "k" else "image", "--dev", "--out",
                    str(tmp_path / f"{name}.pem"))
        assert r.returncode == 0, r.stderr
    r = tsnsign("roots", "--dev", "--pub", str(tmp_path / "r0.pub"), "--pub",
                str(tmp_path / "r1.pub"), "--pub", str(tmp_path / "r2.pub"), "--out",
                str(tmp_path / "roots.json"))
    assert r.returncode == 0, r.stderr
    r = tsnsign("cert", "--root", str(tmp_path / "r0.pem"), "--root-index", "0", "--pub",
                str(tmp_path / "k.pub"), "--serial", "3", "--usage", "app,golden", "--out",
                str(tmp_path / "k.kcrt"))
    assert r.returncode == 0, r.stderr
    for slot in ("A", "B"):
        out = tmp_path / f"{slot}.tsn"
        r = tsnsign("sign", "--key", str(tmp_path / "k.pem"), "--cert", str(tmp_path / "k.kcrt"),
                    "--slot", slot, "--version", "2.1.7+3", "--counter", "9", "--trial-deadline",
                    "60", "--in", str(raw_input(tmp_path, slot)), "--out", str(out), "--log",
                    str(tmp_path / "log.jsonl"))
        assert r.returncode == 0, r.stderr
        r = tsnsign("verify", "--roots", str(tmp_path / "roots.json"), "--in", str(out), "--slot",
                    slot, "--prod")
        assert r.returncode == 0 and r.stdout.startswith("OK"), r.stdout
        r = tsnsign("inspect", "--in", str(out), "--json")
        d = json.loads(r.stdout)
        assert d["slot"] == slot and d["version"] == "2.1.7+3"
        assert d["security_counter"] == 9 and d["trial_deadline_s"] == 60
        assert d["certificate"]["key_serial"] == 3 and not d["dev_signed"]
        assert tsnsign("inspect", "--in", str(out)).stdout.count("load_addr") == 1
    # bundle: both builds, manifest signed by the image key
    r = tsnsign("bundle", "--a", str(tmp_path / "A.tsn"), "--b", str(tmp_path / "B.tsn"), "--key",
                str(tmp_path / "k.pem"), "--roots", str(tmp_path / "roots.json"), "--out",
                str(tmp_path / "rel.tsnb"))
    assert r.returncode == 0, r.stderr
    with tarfile.open(tmp_path / "rel.tsnb") as tar:
        man = json.loads(tar.extractfile("manifest.json").read())  # type: ignore[union-attr]
        sig = tar.extractfile("manifest.sig").read()  # type: ignore[union-attr]
        mbytes = tar.extractfile("manifest.json").read()  # type: ignore[union-attr]
    assert man["format"] == "tsn-bundle/1" and man["security_counter"] == 9
    assert [i["load_addr"] for i in man["images"]] == ["0x08020200", "0x08080200"]
    import hashlib

    kpub = bytes.fromhex((tmp_path / "k.pub").read_text())
    assert fmt.ed25519_ok(kpub, sig, b"TSN1-BND" + hashlib.sha256(mbytes).digest())
    # swapping A and B is refused
    r = tsnsign("bundle", "--a", str(tmp_path / "B.tsn"), "--b", str(tmp_path / "A.tsn"), "--key",
                str(tmp_path / "k.pem"), "--out", str(tmp_path / "bad.tsnb"))
    assert r.returncode == 2


def test_tool01_sign_rejects_wrong_slot_and_signed_input(tmp_path: Path) -> None:
    inp = raw_input(tmp_path, "A")
    r = tsnsign("sign", "--key", str(KEYS / "dev-image-k1.pem"), "--cert",
                str(KEYS / "dev-image-k1.kcrt"), "--slot", "B", "--version", "1.0.0",
                "--counter", "1", "--in", str(inp), "--out", str(tmp_path / "x.tsn"), "--log",
                str(tmp_path / "l"))
    assert r.returncode == 2 and "linked for another slot" in r.stderr
    signed = sign(tmp_path, "A")
    r = tsnsign("sign", "--key", str(KEYS / "dev-image-k1.pem"), "--cert",
                str(KEYS / "dev-image-k1.kcrt"), "--slot", "A", "--version", "1.0.0",
                "--counter", "1", "--in", str(signed), "--out", str(tmp_path / "y.tsn"), "--log",
                str(tmp_path / "l"))
    assert r.returncode == 2 and "not blank" in r.stderr


@pytest.mark.skipif(not have("arm-none-eabi-gcc"), reason="needs arm-none-eabi-gcc")
def test_tool01_sign_elf(tmp_path: Path, roots: list[bytes], hostlib: ctypes.CDLL) -> None:
    """An ELF linked at slot B base with the 512-byte .image_header section."""
    src = tmp_path / "t.S"
    src.write_text(
        ".syntax unified\n.thumb\n.section .image_header,\"a\"\n.fill 512,1,0xff\n"
        ".section .isr_vector,\"a\"\n.word 0x2001f000\n.word reset+1\n"
        ".text\n.thumb_func\nreset: b reset\n"
    )
    ld = tmp_path / "t.ld"
    ld.write_text(
        "MEMORY { SLOT (rx) : ORIGIN = 0x08080000, LENGTH = 384K }\n"
        "SECTIONS { .image_header : { KEEP(*(.image_header)) } > SLOT\n"
        ".isr_vector : { KEEP(*(.isr_vector)) } > SLOT\n .text : { *(.text*) } > SLOT }\n"
    )
    elf = tmp_path / "t.elf"
    subprocess.run(["arm-none-eabi-gcc", "-nostdlib", "-mcpu=cortex-m4", "-T", str(ld), str(src),
                    "-o", str(elf)], check=True)
    out = sign(tmp_path, "B", inp=elf)
    img = out.read_bytes()
    assert py_verify(roots, img, "B") == 0
    assert c_verify(hostlib, roots, img, "B") == 0


def test_tool01_cert_refuses_bad_keys(tmp_path: Path) -> None:
    # identity point and a mixed-order key (Wycheproof tcId 160's key)
    wp = json.loads((VEC / "wycheproof" / "ed25519_test.json").read_text())
    mixed = next(bytes.fromhex(g["publicKey"]["pk"]) for g in wp["testGroups"]
                 if len(g["publicKey"]["pk"]) == 64 and edmath.decode(bytes.fromhex(
                     g["publicKey"]["pk"])) is not None and not edmath.is_prime_order(
                     bytes.fromhex(g["publicKey"]["pk"])) and not edmath.is_small_order(
                     bytes.fromhex(g["publicKey"]["pk"])))
    for name, pub in (("identity", b"\x01" + b"\x00" * 31), ("mixed", mixed)):
        (tmp_path / f"{name}.pub").write_text(pub.hex())
        r = tsnsign("cert", "--root", str(KEYS / "dev-root0.pem"), "--root-index", "0", "--pub",
                    str(tmp_path / f"{name}.pub"), "--serial", "5", "--usage", "app", "--out",
                    str(tmp_path / "x.kcrt"))
        assert r.returncode == 3 and "prime order" in r.stderr, name


# ---- TOOL-02 ------------------------------------------------------------------


@pytest.fixture(scope="module")
def signed_a(tmp_path_factory: pytest.TempPathFactory) -> bytes:
    return sign(tmp_path_factory.mktemp("a"), "A").read_bytes()


def test_tool02_c_accepts_python_images(tmp_path: Path, roots: list[bytes],
                                        hostlib: ctypes.CDLL) -> None:
    for slot in ("A", "B", "golden"):
        img = sign(tmp_path, slot, ctr=3).read_bytes()
        assert c_verify(hostlib, roots, img, slot) == 0
        assert py_verify(roots, img, slot) == 0
        if slot != "golden":  # the golden image has its own counter domain
            assert c_verify(hostlib, roots, img, slot, floor=4) == fmt.Reason.COUNTER_LOW
        assert c_verify(hostlib, roots, img, slot, prod=True) == fmt.Reason.DEV_KEY


@settings(max_examples=600, deadline=None, suppress_health_check=[HealthCheck.function_scoped_fixture])
@given(pos=st.integers(min_value=0), delta=st.integers(min_value=1, max_value=255))
def test_tool02_every_mutation_rejected_by_both(signed_a: bytes, roots: list[bytes],
                                                hostlib: ctypes.CDLL, pos: int,
                                                delta: int) -> None:
    img = bytearray(signed_a)
    pos %= len(img)
    img[pos] = (img[pos] + delta) & 0xFF
    c = c_verify(hostlib, roots, bytes(img), "A")
    p = py_verify(roots, bytes(img), "A")
    assert c == p, f"byte {pos:#x}: C {c:#x} Python {p:#x}"
    assert c != 0, f"mutation at {pos:#x} was accepted"


def test_tool02_exhaustive_header_and_tlv_bytes(signed_a: bytes, roots: list[bytes],
                                                hostlib: ctypes.CDLL) -> None:
    """Every byte outside the payload, each flipped by 0x01 and 0x80."""
    payload_end = 0x200 + struct.unpack_from("<I", signed_a, 8)[0]
    positions = list(range(0, 0x40)) + [0x1FF] + list(range(payload_end, len(signed_a)))
    for pos in positions:
        for x in (0x01, 0x80):
            img = bytearray(signed_a)
            img[pos] ^= x
            c = c_verify(hostlib, roots, bytes(img), "A")
            p = py_verify(roots, bytes(img), "A")
            assert c == p and c != 0, f"byte {pos:#x}^{x:#x}: C {c:#x} Python {p:#x}"


# ---- TOOL-03 ------------------------------------------------------------------


def test_tool03_layout(signed_a: bytes) -> None:
    img = signed_a
    magic, hv, hs, psize, load, prot, itype, slot, flags, r0, r1 = struct.unpack_from(
        "<IHHIIHBBIII", img)
    assert (magic, hv, hs) == (0x314E5354, 1, 0x200) and img[:4] == b"TSN1"
    assert load == 0x08020200 and (itype, slot) == (1, 0) and flags == 1 and r0 == r1 == 0
    assert set(img[0x20:0x200]) == {0xFF} and psize % 4 == 0
    po = 0x200 + psize
    assert struct.unpack_from("<HH", img, po) == (0x7408, prot)
    types = []
    off = po + 4
    while off < po + prot:
        t, ln = struct.unpack_from("<HH", img, off)
        types.append((t, ln))
        off += 4 + ((ln + 3) & ~3)
    assert types[:3] == [(0x0101, 8), (0x0102, 4), (0x0103, 8)]
    un = po + prot
    assert struct.unpack_from("<HH", img, un) == (0x7409, 224) and len(img) == un + 224
    assert [struct.unpack_from("<HH", img, un + o) for o in (4, 40, 156)] == [
        (0x0201, 32), (0x0202, 112), (0x0203, 64)]
    kc = img[un + 44 : un + 156]
    assert kc[:4] == b"KCRT" and kc[4] == 1


def test_tool03_shared_vectors_both_verifiers(roots: list[bytes], hostlib: ctypes.CDLL) -> None:
    vecs = json.loads((VEC / "images" / "expected.json").read_text())
    assert len(vecs) == 17
    for v in vecs:
        img = (VEC / "images" / v["file"]).read_bytes()
        pol = v["policy"]
        dg = ctypes.create_string_buffer(32)
        c = hostlib.tsn_host_verify(img, len(img), SLOT_CODE[v["slot"]], b"".join(roots),
                                    pol.get("app_floor", 0), pol.get("golden_floor", 0),
                                    pol.get("key_serial_floor", 0),
                                    pol.get("root_revoked_mask", 0),
                                    int(pol.get("production", False)), 1, dg)
        try:
            fmt.verify(img, v["slot"], fmt.Policy(roots, **pol))
            p = 0
        except fmt.VerifyError as e:
            p = int(e.reason)
        assert c == p == v["reason"], v["file"]


# ---- TOOL-04 ------------------------------------------------------------------


@pytest.mark.skipif(not have("softhsm2-util"), reason="pending softhsm2 (system package)")
def test_tool04_pkcs11_softhsm(tmp_path: Path, roots: list[bytes]) -> None:
    conf = tmp_path / "softhsm2.conf"
    (tmp_path / "tokens").mkdir()
    conf.write_text(f"directories.tokendir = {tmp_path / 'tokens'}\n")
    env = {"SOFTHSM2_CONF": str(conf)}
    import os

    os.environ.update(env)
    subprocess.run(["softhsm2-util", "--init-token", "--free", "--label", "tsn-release",
                    "--pin", "1234", "--so-pin", "5678"], check=True, capture_output=True)
    module = next(p for p in ("/usr/lib/softhsm/libsofthsm2.so",
                              "/usr/lib/x86_64-linux-gnu/softhsm/libsofthsm2.so") if Path(p).exists())
    subprocess.run(["pkcs11-tool", "--module", module, "--login", "--pin", "1234", "--keypairgen",
                    "--key-type", "EC:edwards25519", "--label", "image-k3"], check=True,
                   capture_output=True)
    from tsnsign.keys import Pkcs11Signer

    uri = f"pkcs11:token=tsn-release;object=image-k3?module-path={module}&pin-value=1234"
    s = Pkcs11Signer(uri)
    (tmp_path / "k3.pub").write_text(s.public_key().hex())
    r = tsnsign("cert", "--root", str(KEYS / "dev-root0.pem"), "--root-index", "0", "--pub",
                str(tmp_path / "k3.pub"), "--serial", "3", "--usage", "app", "--dev", "--out",
                str(tmp_path / "k3.kcrt"))
    assert r.returncode == 0, r.stderr
    out = tmp_path / "a.tsn"
    r = tsnsign("sign", "--key", uri, "--cert", str(tmp_path / "k3.kcrt"), "--slot", "A",
                "--version", "1.0.0", "--counter", "1", "--in", str(raw_input(tmp_path, "A")),
                "--out", str(out), "--log", str(tmp_path / "l"))
    assert r.returncode == 0, r.stderr
    assert py_verify(roots, out.read_bytes(), "A") == 0


# ---- TOOL-05 ------------------------------------------------------------------


def _ceremony(out: Path) -> subprocess.CompletedProcess[str]:
    import sys

    return subprocess.run([sys.executable, str(ROOT / "tools" / "ceremony" / "ceremony.py"), "--out",
                           str(out), "--dry-run", "--people", "test"], capture_output=True, text=True)


def test_tool05_ceremony_dry_run(tmp_path: Path) -> None:
    """docs/key-ceremony.md steps 2 to 5, end to end with throwaway keys."""
    out = tmp_path / "ceremony"
    r = _ceremony(out)
    assert r.returncode == 0, r.stderr
    t = (out / "transcript.txt").read_text()
    assert t.count("root ") >= 3 and "DRY RUN" in t
    assert "certificate serial 1 (root 0)" in t and "certificate serial 9 (root 0)" in t
    # every private key is encrypted (production keys are never written in clear)
    for name in ("root0", "root1", "root2", "image-k1", "diag-d1"):
        assert b"ENCRYPTED PRIVATE KEY" in (out / f"{name}.pem").read_bytes(), name

    # step 4: both certificates are root 0's, with the document's usage and serial
    roots_doc = json.loads((out / "roots.json").read_text())
    roots = [bytes.fromhex(h) for h in roots_doc["roots"]]
    assert roots_doc["profile"] == "prod" and len(roots) == 3
    for stem, usage, serial in (("image-k1", fmt.USAGE_APP | fmt.USAGE_GOLDEN, 1),
                                ("diag-d1", fmt.USAGE_DIAG, 9)):
        kc = fmt.KeyCert.decode((out / f"{stem}.kcrt").read_bytes())
        assert kc.format_ok() and kc.root_index == 0 and kc.flags == 0
        assert (kc.key_usage, kc.key_serial) == (usage, serial)
        assert fmt.ed25519_ok(roots[0], kc.signature, fmt.CTX_KC + kc.tbs())

    # step 5: the C table holds exactly the three root public keys and nothing else
    table = (out / "root_keys_prod.c").read_text()
    assert 'tsn_root_profile[] = "prod"' in table and roots_doc["fingerprint"] in table
    rows = [ln for ln in table.splitlines() if ln.strip().startswith("{0x")]
    assert [bytes(int(x, 16) for x in ln.strip(" {},").split(", ")) for ln in rows] == roots
    assert "PRIVATE" not in table
    from tsnsign.cli import root_table_c
    assert table == root_table_c(roots, "prod", "tools/ceremony/ceremony.py from roots.json")

    # the outputs sign and verify a production image
    (tmp_path / "pw").write_text((out / "image-k1.pass").read_text())
    img = tmp_path / "a.tsn"
    r = tsnsign("sign", "--key", str(out / "image-k1.pem"), "--passphrase-file",
                str(tmp_path / "pw"), "--cert", str(out / "image-k1.kcrt"), "--slot", "A",
                "--version", "1.0.0", "--counter", "1", "--in", str(raw_input(tmp_path, "A")),
                "--out", str(img), "--log", str(tmp_path / "l"))
    assert r.returncode == 0, r.stderr
    r = tsnsign("verify", "--roots", str(out / "roots.json"), "--in", str(img), "--slot", "A",
                "--prod")
    assert r.returncode == 0, r.stdout


def test_tool05_ceremony_refuses_output_inside_the_repo() -> None:
    r = _ceremony(ROOT / "build" / "ceremony-must-not-exist")
    assert r.returncode == 2 and "inside the repository" in r.stderr
    assert not (ROOT / "build" / "ceremony-must-not-exist").exists()


# ---- TOOL-06 ------------------------------------------------------------------


def test_tool06_signing_log_and_exit_codes(tmp_path: Path) -> None:
    out = sign(tmp_path, "A")
    sign(tmp_path, "B", ctr=6)
    lines = (tmp_path / "signing-log.jsonl").read_text().splitlines()
    assert len(lines) == 2
    e = json.loads(lines[0])
    assert set(e) == {"utc", "input_sha256", "output_sha256", "key", "slot", "version", "counter"}
    import hashlib

    assert e["output_sha256"] == hashlib.sha256(out.read_bytes()).hexdigest()
    # 1: verification failure; 2: usage; 3: key
    r = tsnsign("verify", "--roots", str(KEYS / "roots.json"), "--in", str(out), "--slot", "A",
                "--prod")
    assert r.returncode == 1 and "DEV_KEY" in r.stdout
    assert tsnsign("sign", "--slot", "A").returncode == 2
    assert tsnsign("sign", "--key", str(tmp_path / "missing.pem"), "--cert",
                   str(KEYS / "dev-image-k1.kcrt"), "--slot", "A", "--version", "1.0.0",
                   "--counter", "1", "--in", str(raw_input(tmp_path, "A")), "--out",
                   str(tmp_path / "z"), "--log", str(tmp_path / "l")).returncode == 3
    # SB-TOOL-07: no unencrypted key without --dev, and never print a private key
    r = tsnsign("keygen", "--type", "image", "--out", str(tmp_path / "plain.pem"))
    assert r.returncode == 3 and not (tmp_path / "plain.pem").exists()
    r = tsnsign("keygen", "--type", "image", "--dev", "--out", str(tmp_path / "d.pem"))
    assert "PRIVATE" not in r.stdout + r.stderr
    assert oct((tmp_path / "d.pem").stat().st_mode & 0o777) == "0o600"
    assert shutil.which("python3")
