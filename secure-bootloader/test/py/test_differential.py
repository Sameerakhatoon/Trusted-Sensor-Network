# SPDX-License-Identifier: Apache-2.0
"""Differential tests of the C libraries against Python's standard library.

UT-05 (second half): 10,000 random messages hashed by lib/crypto/sha256.c
      and by hashlib must agree (SB-CRY-02).
UT-02/UT-01 (extra): random CRC-32 against zlib, COBS round trips.
"""

from __future__ import annotations

import ctypes
import hashlib
import random
import zlib


def test_ut05_sha256_random_differential(hostlib: ctypes.CDLL) -> None:
    rng = random.Random(0x5EED)
    out = ctypes.create_string_buffer(32)
    for i in range(10_000):
        n = rng.choice([rng.randrange(0, 130), rng.randrange(0, 5000)])
        msg = rng.randbytes(n)
        hostlib.tsn_host_sha256(msg, n, out)
        assert out.raw == hashlib.sha256(msg).digest(), f"case {i}, {n} bytes"


def test_ut02_crc32_random_differential(hostlib: ctypes.CDLL) -> None:
    rng = random.Random(7)
    for _ in range(2000):
        msg = rng.randbytes(rng.randrange(0, 2000))
        assert hostlib.tsn_host_crc32(msg, len(msg)) == zlib.crc32(msg)


def test_ut01_cobs_random_round_trips(hostlib: ctypes.CDLL) -> None:
    rng = random.Random(11)
    for _ in range(3000):
        n = rng.randrange(0, 1100)
        zeros = rng.random()
        msg = bytes(0 if rng.random() < zeros else rng.randrange(1, 256) for _ in range(n))
        assert hostlib.tsn_host_cobs_roundtrip(msg, n) > 0
