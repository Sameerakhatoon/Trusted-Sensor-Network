# SPDX-License-Identifier: Apache-2.0
"""tsnsign command line (spec s6.10).

Exit codes (SB-TOOL-01): 0 success, 1 verification failure, 2 usage
error, 3 key or token error.
"""

from __future__ import annotations

import datetime
import hashlib
import io
import json
import re
import subprocess
import sys
import tarfile
from pathlib import Path
from typing import Any

import click

from . import edmath, fmt
from .keys import KeyError_, fingerprint, generate, load_public, load_signer

EXIT_VERIFY, EXIT_USAGE, EXIT_KEY = 1, 2, 3


class UsageError_(Exception):
    pass


def _passphrase(path: str | None) -> bytes | None:
    if path is None:
        return None
    return Path(path).read_bytes().rstrip(b"\r\n")


def _int(s: str) -> int:
    return int(s, 0)


def parse_version(s: str) -> tuple[int, int, int, int]:
    m = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)(?:\+(\d+))?", s)
    if not m:
        raise UsageError_(f"bad version {s!r}, expected MAJOR.MINOR.PATCH[+BUILD]")
    ma, mi, pa, b = (int(x) if x else 0 for x in m.groups())
    if ma > 255 or mi > 255 or pa > 65535 or b > 0xFFFFFFFF:
        raise UsageError_("version field out of range")
    return ma, mi, pa, b


def parse_hw(s: str) -> tuple[int, int, int, int]:
    m = re.fullmatch(r"(0x[0-9a-fA-F]+|\d+):(\d+)-(\d+):(\d+)", s)
    if not m:
        raise UsageError_(f"bad --hw {s!r}, expected BOARD:REVMIN-REVMAX:FLASHKB")
    return (int(m.group(1), 0), int(m.group(2)), int(m.group(3)), int(m.group(4)))


def load_roots(path: str) -> tuple[list[bytes], dict[str, Any]]:
    doc = json.loads(Path(path).read_text())
    roots = [bytes.fromhex(r) for r in doc["roots"]]
    if len(roots) != 3 or any(len(r) != 32 for r in roots):
        raise UsageError_("roots file must hold three 32-byte keys")
    return roots, doc


def roots_fingerprint(roots: list[bytes]) -> str:
    return "sha256:" + hashlib.sha256(b"".join(roots)).hexdigest()


def read_input(path: str, slot: str) -> bytes:
    """Return the slot image: 512-byte 0xFF header region, then the payload."""
    _, base, size = fmt.SLOTS[slot]
    data = Path(path).read_bytes()
    if data[:4] == b"\x7fELF":
        data = elf_to_image(data, base, size)
    if len(data) < fmt.IMG_HDR_SIZE + 8:
        raise UsageError_("input too small")
    if any(b != 0xFF for b in data[: fmt.IMG_HDR_SIZE]):
        raise UsageError_("header region is not blank (0xFF): already signed, or not linked "
                          "with the 512-byte .image_header section")
    return data


def elf_to_image(data: bytes, base: int, size: int) -> bytes:
    from elftools.elf.elffile import ELFFile  # type: ignore[import-untyped]

    elf = ELFFile(io.BytesIO(data))
    img = bytearray(b"\xff" * size)
    top = 0
    for seg in elf.iter_segments():
        if seg["p_type"] != "PT_LOAD" or seg["p_filesz"] == 0:
            continue
        addr = seg["p_paddr"]
        if not base <= addr < base + size or addr + seg["p_filesz"] > base + size:
            raise UsageError_(f"segment at {addr:#010x} is outside the slot at {base:#010x}")
        off = addr - base
        img[off : off + seg["p_filesz"]] = seg.data()
        top = max(top, off + seg["p_filesz"])
    return bytes(img[:top])


def parse_build_id(arg: str | None) -> bytes | None:
    if arg is None:
        return None
    if arg == "auto":
        try:
            out = subprocess.run(["git", "rev-parse", "HEAD"], capture_output=True, text=True,
                                 check=True).stdout.strip()
        except (OSError, subprocess.CalledProcessError):
            raise UsageError_("--build-id auto: not inside a git checkout") from None
        arg = out
    raw = bytes.fromhex(arg)
    if len(raw) != 20:
        raise UsageError_("build id must be a 40-hex-digit SHA-1")
    return raw


def sign_image(data: bytes, slot: str, spec: fmt.ImageSpec, cert: bytes, signer: Any) -> bytes:
    _, base, size = fmt.SLOTS[slot]
    payload = data[fmt.IMG_HDR_SIZE :].rstrip(b"\xff")
    payload += b"\xff" * ((-len(payload)) % 4)
    if len(payload) < 8:
        raise UsageError_("payload too small for a vector table")
    load = base + fmt.IMG_HDR_SIZE
    rv = int.from_bytes(payload[4:8], "little")
    if not rv & 1 or not load <= (rv & ~1) < load + len(payload):
        raise UsageError_(f"reset vector {rv:#010x} is not inside slot {slot} at {load:#010x}: "
                          "the input was linked for another slot")
    kc = fmt.KeyCert.decode(cert)
    if kc.public_key != signer.public_key():
        raise KeyError_("the certificate does not certify this signing key")
    spec.dev = bool(kc.flags & fmt.KCRT_FLAG_DEV)
    body, _ = fmt.build_unsigned(payload, spec)
    return fmt.finish(body, cert, signer.sign(fmt.image_message(body)))


def append_log(path: Path, entry: dict[str, Any]) -> None:
    with open(path, "a") as f:
        f.write(json.dumps(entry, sort_keys=True) + "\n")


@click.group()
def main() -> None:
    """Sign and inspect TSN1 images for the secure bootloader."""


@main.command()
@click.option("--type", "ktype", type=click.Choice(["root", "image", "diag"]), required=True)
@click.option("--out", required=True, type=click.Path(dir_okay=False))
@click.option("--dev", is_flag=True, help="allow an unencrypted key (development only)")
@click.option("--passphrase-file", type=click.Path(exists=True, dir_okay=False))
def keygen(ktype: str, out: str, dev: bool, passphrase_file: str | None) -> None:
    """Generate an Ed25519 key (PKCS#8 PEM) and its .pub (hex)."""
    pub = generate(Path(out), _passphrase(passphrase_file), dev)
    click.echo(f"{ktype} key {out}: public {pub.hex()} ({fingerprint(pub)})")


@main.command()
@click.option("--root", "root_key", required=True)
@click.option("--root-index", type=click.IntRange(0, 2), required=True)
@click.option("--pub", "pub_path", required=True, type=click.Path(exists=True))
@click.option("--serial", type=click.IntRange(1, 65535), required=True)
@click.option("--usage", required=True, help="comma list of app, golden, diag")
@click.option("--board", default="0x4071")
@click.option("--dev", is_flag=True)
@click.option("--passphrase-file", type=click.Path(exists=True, dir_okay=False))
@click.option("--out", required=True)
def cert(root_key: str, root_index: int, pub_path: str, serial: int, usage: str, board: str,
         dev: bool, passphrase_file: str | None, out: str) -> None:
    """Issue a 112-byte key certificate signed by a root (spec s6.9.3)."""
    bits = {"app": fmt.USAGE_APP, "golden": fmt.USAGE_GOLDEN, "diag": fmt.USAGE_DIAG}
    try:
        u = 0
        for name in usage.split(","):
            u |= bits[name.strip()]
    except KeyError:
        raise UsageError_(f"bad --usage {usage!r}") from None
    pub = load_public(pub_path)
    if not edmath.is_prime_order(pub):
        raise KeyError_("refusing to certify a key that is not a canonical point of prime order "
                        "(small-order and mixed-order keys are rejected)")
    signer = load_signer(root_key, _passphrase(passphrase_file))
    kc = fmt.KeyCert(root_index, u, fmt.KCRT_FLAG_DEV if dev else 0, serial, _int(board), pub)
    kc.signature = signer.sign(fmt.CTX_KC + kc.tbs())
    Path(out).write_bytes(kc.encode())
    click.echo(f"certificate {out}: serial {serial}, root {root_index}, usage {usage}, "
               f"key {fingerprint(pub)}")


@main.command()
@click.option("--key", required=True, help="PEM file or pkcs11: URI")
@click.option("--cert", "cert_path", required=True, type=click.Path(exists=True))
@click.option("--slot", type=click.Choice(["A", "B", "golden"]), required=True)
@click.option("--version", "ver", required=True)
@click.option("--counter", type=click.IntRange(0, 0xFFFFFFFF), required=True)
@click.option("--hw", default="0x4071:1-255:1024")
@click.option("--min-key-serial", type=click.IntRange(1, 65535))
@click.option("--revoke-roots", type=str)
@click.option("--trial-deadline", type=click.IntRange(1, 65535))
@click.option("--build-id")
@click.option("--passphrase-file", type=click.Path(exists=True, dir_okay=False))
@click.option("--log", "log_path", default="signing-log.jsonl")
@click.option("--in", "inp", required=True, type=click.Path(exists=True))
@click.option("--out", required=True)
def sign(key: str, cert_path: str, slot: str, ver: str, counter: int, hw: str,
         min_key_serial: int | None, revoke_roots: str | None, trial_deadline: int | None,
         build_id: str | None, passphrase_file: str | None, log_path: str, inp: str,
         out: str) -> None:
    """Fill the header and append the TLVs (spec s6.7), signing with the image key."""
    data = read_input(inp, slot)
    spec = fmt.ImageSpec(slot, parse_version(ver), counter, parse_hw(hw), min_key_serial,
                         _int(revoke_roots) if revoke_roots else None, trial_deadline,
                         parse_build_id(build_id))
    signer = load_signer(key, _passphrase(passphrase_file))
    image = sign_image(data, slot, spec, Path(cert_path).read_bytes(), signer)
    Path(out).write_bytes(image)
    entry = {
        "utc": datetime.datetime.now(datetime.UTC).isoformat(timespec="seconds"),
        "input_sha256": hashlib.sha256(Path(inp).read_bytes()).hexdigest(),
        "output_sha256": hashlib.sha256(image).hexdigest(),
        "key": fingerprint(signer.public_key()),
        "slot": slot,
        "version": ver,
        "counter": counter,
    }
    append_log(Path(log_path), entry)
    click.echo(f"signed {out}: slot {slot}, version {ver}, counter {counter}, {len(image)} bytes")


@main.command()
@click.option("--roots", "roots_path", required=True, type=click.Path(exists=True))
@click.option("--in", "inp", required=True, type=click.Path(exists=True))
@click.option("--slot", type=click.Choice(["A", "B", "golden"]), required=True)
@click.option("--floor", type=int, default=0)
@click.option("--golden-floor", type=int, default=0)
@click.option("--key-serial-floor", type=int, default=0)
@click.option("--root-revoked-mask", type=int, default=0)
@click.option("--prod", is_flag=True)
@click.option("--boot", is_flag=True, help="boot-time rules: skip the blank-tail check")
@click.option("--json", "as_json", is_flag=True)
def verify(roots_path: str, inp: str, slot: str, floor: int, golden_floor: int,
           key_serial_floor: int, root_revoked_mask: int, prod: bool, boot: bool,
           as_json: bool) -> None:
    """Run the device's checks and print the reason code (spec s6.8.4)."""
    roots, _ = load_roots(roots_path)
    pol = fmt.Policy(roots, floor, golden_floor, key_serial_floor, root_revoked_mask, prod)
    try:
        info = fmt.verify(Path(inp).read_bytes(), slot, pol, install=not boot)
    except fmt.VerifyError as e:
        if as_json:
            click.echo(json.dumps({"reason": int(e.reason), "name": e.reason.name}))
        else:
            click.echo(f"FAIL {int(e.reason):#04x} {e}")
        sys.exit(EXIT_VERIFY)
    if as_json:
        click.echo(json.dumps({"reason": 0, "name": "OK", "digest": info.digest.hex()}))
    else:
        click.echo(f"OK 0x00 digest {info.digest.hex()}")


def describe(img: bytes) -> dict[str, Any]:
    slot_id = img[0x13] if len(img) > 0x13 else 0
    name, base, size = fmt.SLOT_BY_ID.get(slot_id, ("A", 0x08020000, 0x60000))
    padded = img + b"\xff" * max(0, size - len(img))
    p = fmt.parse(padded[:size], base, slot_id)
    kc = fmt.KeyCert.decode(p.kcert)
    ma, mi, pa, b = p.semver
    return {
        "slot": name,
        "magic": "TSN1",
        "payload_size": p.payload_size,
        "load_addr": f"{p.load_addr:#010x}",
        "image_type": {1: "application", 2: "golden"}[p.image_type],
        "flags": p.flags,
        "dev_signed": bool(p.flags & fmt.FLAG_DEV_SIGNED),
        "version": f"{ma}.{mi}.{pa}+{b}",
        "security_counter": p.sec_counter,
        "hw_id": {"board": f"{p.hw_id[0]:#06x}", "rev": [p.hw_id[1], p.hw_id[2]],
                  "flash_kb": p.hw_id[3]},
        "build_id": p.build_id.hex() if p.build_id else None,
        "min_key_serial": p.min_key_serial,
        "revoke_roots": p.revoke_roots,
        "trial_deadline_s": p.trial_deadline,
        "unknown_tlvs": [f"{t:#06x}" for t in p.unknown],
        "sha256": p.sha256.hex(),
        "certificate": {
            "root_index": kc.root_index,
            "usage": [n for n, bit in (("app", 1), ("golden", 2), ("diag", 4)) if kc.key_usage & bit],
            "dev": bool(kc.flags & fmt.KCRT_FLAG_DEV),
            "key_serial": kc.key_serial,
            "board_id": f"{kc.board_id:#06x}",
            "public_key": kc.public_key.hex(),
            "fingerprint": fingerprint(kc.public_key),
        },
        "signature": p.sig.hex(),
        "image_size": p.end_off,
    }


@main.command()
@click.option("--in", "inp", required=True, type=click.Path(exists=True))
@click.option("--json", "as_json", is_flag=True)
def inspect(inp: str, as_json: bool) -> None:
    """Print every header field, TLV and the certificate chain."""
    try:
        d = describe(Path(inp).read_bytes())
    except fmt.VerifyError as e:
        click.echo(f"not a well-formed TSN1 image: {e}")
        sys.exit(EXIT_VERIFY)
    if as_json:
        click.echo(json.dumps(d, indent=2))
        return
    for k, v in d.items():
        if isinstance(v, dict):
            click.echo(f"{k}:")
            for k2, v2 in v.items():
                click.echo(f"  {k2:<14} {v2}")
        else:
            click.echo(f"{k:<18} {v}")


@main.command()
@click.option("--a", "a_path", required=True, type=click.Path(exists=True))
@click.option("--b", "b_path", required=True, type=click.Path(exists=True))
@click.option("--golden", "g_path", type=click.Path(exists=True))
@click.option("--key", required=True)
@click.option("--roots", "roots_path", type=click.Path(exists=True))
@click.option("--passphrase-file", type=click.Path(exists=True, dir_okay=False))
@click.option("--out", required=True)
def bundle(a_path: str, b_path: str, g_path: str | None, key: str, roots_path: str | None,
           passphrase_file: str | None, out: str) -> None:
    """Package both slot builds (and golden) with a signed manifest.json."""
    files = [("A", a_path), ("B", b_path)] + ([("golden", g_path)] if g_path else [])
    images = []
    descs = []
    for slot, path in files:
        data = Path(path).read_bytes()
        d = describe(data)
        if d["slot"] != slot:
            raise UsageError_(f"{path} is built for slot {d['slot']}, not {slot}")
        descs.append(d)
        images.append({"slot": slot, "load_addr": d["load_addr"], "file": Path(path).name,
                       "size": len(data), "sha256": hashlib.sha256(data).hexdigest()})
    if descs[0]["version"] != descs[1]["version"] or (
        descs[0]["security_counter"] != descs[1]["security_counter"]
    ):
        raise UsageError_("the A and B builds must carry the same version and counter")
    manifest = {
        "format": "tsn-bundle/1",
        "version": descs[0]["version"],
        "security_counter": descs[0]["security_counter"],
        "board_id": descs[0]["hw_id"]["board"],
        "roots_fingerprint": roots_fingerprint(load_roots(roots_path)[0]) if roots_path else None,
        "images": images,
    }
    mbytes = (json.dumps(manifest, indent=2) + "\n").encode()
    signer = load_signer(key, _passphrase(passphrase_file))
    sig = signer.sign(b"TSN1-BND" + hashlib.sha256(mbytes).digest())
    with tarfile.open(out, "w", format=tarfile.USTAR_FORMAT) as tar:
        members = [("manifest.json", mbytes), ("manifest.sig", sig)]
        members += [(Path(p).name, Path(p).read_bytes()) for _, p in files]
        for name, blob in members:
            ti = tarfile.TarInfo(name)
            ti.size = len(blob)
            ti.mtime = 0
            ti.mode = 0o644
            tar.addfile(ti, io.BytesIO(blob))
    click.echo(f"bundle {out}: {len(files)} images, version {manifest['version']}")


@main.command("roots")
@click.option("--pub", "pubs", multiple=True, required=True, type=click.Path(exists=True))
@click.option("--dev", is_flag=True)
@click.option("--out", required=True)
@click.option("--c-out", type=click.Path(dir_okay=False), help="also write a C source table")
def roots_cmd(pubs: tuple[str, ...], dev: bool, out: str, c_out: str | None) -> None:
    """Collect the three root public keys into roots.json (and a C table)."""
    keys = [load_public(p) for p in pubs]
    if len(keys) != 3:
        raise UsageError_("exactly three --pub files")
    for k in keys:
        if not edmath.is_prime_order(k):
            raise KeyError_("a root key is not of prime order")
    profile = "dev" if dev else "prod"
    doc = {"profile": profile, "roots": [k.hex() for k in keys], "fingerprint": roots_fingerprint(keys)}
    Path(out).write_text(json.dumps(doc, indent=2) + "\n")
    if c_out:
        Path(c_out).write_text(root_table_c(keys, profile, f"tsnsign roots from {out}"))
    click.echo(f"roots {out}: {doc['fingerprint']}")


def root_table_c(keys: list[bytes], profile: str, source: str) -> str:
    """The C root table (lib/keys/root_keys_*.c) from the three root PUBLIC keys
    only; shared by `tsnsign roots` and tools/ceremony/ceremony.py."""
    if len(keys) != 3 or any(len(k) != 32 for k in keys):
        raise UsageError_("a root table needs three 32-byte public keys")
    lines = ["/* SPDX-License-Identifier: Apache-2.0 */",
             f"/* Generated by {source}; do not edit. */",
             '#include "root_keys.h"', "",
             f"/* {profile} roots, {roots_fingerprint(keys)} */",
             "const uint8_t tsn_root_keys[TSN_ROOT_COUNT][32] = {"]
    for k in keys:
        hexes = ", ".join(f"0x{b:02x}" for b in k)
        lines.append(f"    {{{hexes}}},")
    lines += ["};", f"const char tsn_root_profile[] = \"{profile}\";", ""]
    return "\n".join(lines)


def run() -> None:
    try:
        main(standalone_mode=False)
    except click.exceptions.Exit as e:
        sys.exit(e.exit_code)
    except click.UsageError as e:
        e.show()
        sys.exit(EXIT_USAGE)
    except click.Abort:
        sys.exit(EXIT_USAGE)
    except UsageError_ as e:
        click.echo(f"usage error: {e}", err=True)
        sys.exit(EXIT_USAGE)
    except KeyError_ as e:
        click.echo(f"key error: {e}", err=True)
        sys.exit(EXIT_KEY)
    except fmt.VerifyError as e:
        click.echo(f"verification failed: {e}", err=True)
        sys.exit(EXIT_VERIFY)


if __name__ == "__main__":
    run()
