# SPDX-License-Identifier: Apache-2.0
"""Key files, signers and the PKCS#11 backend (spec s6.9.5, SB-TOOL-06, -07).

Private keys are PKCS#8 PEM. Production keys are always encrypted with a
passphrase; an unencrypted key is written only with --dev (SB-TOOL-07).
The PKCS#11 signer takes an RFC 7512 style URI, for example
  pkcs11:token=tsn-release;object=image-k2?module-path=/usr/lib/softhsm/libsofthsm2.so&pin-value=1234
and signs with CKM_EDDSA (the 40-byte message, so tokens that cannot
stream EdDSA input still work: ADR-05).
"""

from __future__ import annotations

import hashlib
import os
from pathlib import Path
from typing import Protocol
from urllib.parse import unquote

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

from . import edmath


class KeyError_(Exception):
    """Key or token problem: CLI exit code 3."""


class Signer(Protocol):
    def public_key(self) -> bytes: ...

    def sign(self, msg: bytes) -> bytes: ...


def fingerprint(pub: bytes) -> str:
    return "sha256:" + hashlib.sha256(pub).hexdigest()


class FileSigner:
    def __init__(self, key: Ed25519PrivateKey) -> None:
        self._k = key

    def public_key(self) -> bytes:
        return self._k.public_key().public_bytes(
            serialization.Encoding.Raw, serialization.PublicFormat.Raw
        )

    def sign(self, msg: bytes) -> bytes:
        return self._k.sign(msg)


def generate(out: Path, passphrase: bytes | None, dev: bool) -> bytes:
    if passphrase is None and not dev:
        raise KeyError_("refusing to write an unencrypted private key without --dev")
    k = Ed25519PrivateKey.generate()
    enc: serialization.KeySerializationEncryption
    if passphrase is None:
        enc = serialization.NoEncryption()
    else:
        enc = serialization.BestAvailableEncryption(passphrase)
    pem = k.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, enc)
    fd = os.open(out, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(pem)
    pub = FileSigner(k).public_key()
    if not edmath.is_prime_order(pub):  # cannot happen for a generated key
        raise KeyError_("generated key is not of prime order")
    out.with_suffix(".pub").write_text(pub.hex() + "\n")
    return pub


def load_signer(spec: str, passphrase: bytes | None) -> Signer:
    if spec.startswith("pkcs11:"):
        return Pkcs11Signer(spec)
    try:
        data = Path(spec).read_bytes()
        key = serialization.load_pem_private_key(data, password=passphrase)
    except (OSError, ValueError, TypeError) as e:
        raise KeyError_(f"cannot load key {spec}: {e}") from None
    if not isinstance(key, Ed25519PrivateKey):
        raise KeyError_("not an Ed25519 key")
    return FileSigner(key)


def load_public(path: str) -> bytes:
    text = Path(path).read_text().strip()
    try:
        raw = bytes.fromhex(text)
    except ValueError:
        raise KeyError_(f"{path}: expected 64 hex digits") from None
    if len(raw) != 32:
        raise KeyError_(f"{path}: expected a 32-byte key")
    return raw


def parse_pkcs11_uri(uri: str) -> dict[str, str]:
    body = uri[len("pkcs11:") :]
    path, _, query = body.partition("?")
    attrs: dict[str, str] = {}
    for part in path.split(";"):
        if "=" in part:
            k, v = part.split("=", 1)
            attrs[k] = unquote(v)
    for part in query.split("&"):
        if "=" in part:
            k, v = part.split("=", 1)
            attrs[k] = unquote(v)
    return attrs


class Pkcs11Signer:
    """CKM_EDDSA signing through PyKCS11 (tested in CI against SoftHSM2)."""

    def __init__(self, uri: str) -> None:
        try:
            import PyKCS11  # type: ignore[import-untyped]
        except ImportError:
            raise KeyError_("PyKCS11 is not installed") from None
        a = parse_pkcs11_uri(uri)
        module = a.get("module-path") or os.environ.get("TSN_PKCS11_MODULE")
        if not module:
            raise KeyError_("no PKCS#11 module (module-path or TSN_PKCS11_MODULE)")
        self._p = PyKCS11
        lib = PyKCS11.PyKCS11Lib()
        lib.load(module)
        slot = None
        for s in lib.getSlotList(tokenPresent=True):
            if lib.getTokenInfo(s).label.strip() == a.get("token", ""):
                slot = s
                break
        if slot is None:
            raise KeyError_(f"token {a.get('token')!r} not found")
        self._sess = lib.openSession(slot)
        pin = a.get("pin-value") or os.environ.get("TSN_PKCS11_PIN")
        if pin:
            self._sess.login(pin)
        label = a.get("object", "")
        priv = self._sess.findObjects(
            [(PyKCS11.CKA_CLASS, PyKCS11.CKO_PRIVATE_KEY), (PyKCS11.CKA_LABEL, label)]
        )
        pub = self._sess.findObjects(
            [(PyKCS11.CKA_CLASS, PyKCS11.CKO_PUBLIC_KEY), (PyKCS11.CKA_LABEL, label)]
        )
        if not priv or not pub:
            raise KeyError_(f"key object {label!r} not found")
        self._priv = priv[0]
        point = bytes(self._sess.getAttributeValue(pub[0], [PyKCS11.CKA_EC_POINT])[0])
        # CKA_EC_POINT is a DER OCTET STRING (04 20 || key) on SoftHSM2.
        self._pub = point[-32:]

    def public_key(self) -> bytes:
        return self._pub

    def sign(self, msg: bytes) -> bytes:
        mech = self._p.Mechanism(self._p.CKM_EDDSA, None)
        return bytes(self._sess.sign(self._priv, msg, mech))
