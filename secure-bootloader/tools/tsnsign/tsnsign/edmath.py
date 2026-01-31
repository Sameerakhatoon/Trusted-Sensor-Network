# SPDX-License-Identifier: Apache-2.0
"""Minimal Edwards25519 point arithmetic for public-key validation.

Signing and verification use the 'cryptography' package. This module only
answers one question that the libraries do not: is a 32-byte public key a
canonical encoding of a point of prime order L? `tsnsign cert` refuses to
certify any other key, because Monocypher 4.0.2 (the device verifier) does
not reject mixed-order keys (see lib/crypto/ed25519_port.c).

Formulas: RFC 8032 section 5.1 (extended homogeneous coordinates, point
decoding in 5.1.3).
"""

from __future__ import annotations

P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493
D = (-121665 * pow(121666, P - 2, P)) % P
SQRT_M1 = pow(2, (P - 1) // 4, P)

Point = tuple[int, int, int, int]
IDENTITY: Point = (0, 1, 1, 0)


def _add(p: Point, q: Point) -> Point:
    x1, y1, z1, t1 = p
    x2, y2, z2, t2 = q
    a = (y1 - x1) * (y2 - x2) % P
    b = (y1 + x1) * (y2 + x2) % P
    c = 2 * t1 * t2 * D % P
    d = 2 * z1 * z2 % P
    e, f, g, h = b - a, d - c, d + c, b + a
    return (e * f % P, g * h % P, f * g % P, e * h % P)


def _mul(k: int, p: Point) -> Point:
    q = IDENTITY
    while k > 0:
        if k & 1:
            q = _add(q, p)
        p = _add(p, p)
        k >>= 1
    return q


def _is_identity(p: Point) -> bool:
    x, y, z, _ = p
    return x % P == 0 and (y - z) % P == 0


def decode(enc: bytes) -> Point | None:
    """RFC 8032 s5.1.3. Returns None for a non-canonical or invalid encoding."""
    if len(enc) != 32:
        return None
    y = int.from_bytes(enc, "little")
    sign = y >> 255
    y &= (1 << 255) - 1
    if y >= P:
        return None
    u = (y * y - 1) % P
    v = (D * y * y + 1) % P
    x = u * pow(v, 3, P) * pow(u * pow(v, 7, P), (P - 5) // 8, P) % P
    if (v * x * x - u) % P != 0:
        if (v * x * x + u) % P != 0:
            return None
        x = x * SQRT_M1 % P
    if x == 0 and sign == 1:
        return None
    if (x & 1) != sign:
        x = P - x
    return (x, y, 1, x * y % P)


def is_small_order(enc: bytes) -> bool:
    pt = decode(enc)
    return pt is not None and _is_identity(_mul(8, pt))


def is_prime_order(enc: bytes) -> bool:
    """True if enc decodes canonically to a non-identity point with [L]P = O."""
    pt = decode(enc)
    if pt is None or _is_identity(pt):
        return False
    return _is_identity(_mul(L, pt))
