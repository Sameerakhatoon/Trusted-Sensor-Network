# ADR-04: Monocypher 4.x as the verifier

Status: Accepted

## Candidates
TweetNaCl (tiny, about 0.6 s per verify at 168 MHz by the Salty measurements), compact25519
(small, slower, unaudited), MCUboot's fiat-crypto with tinycrypt SHA-512 (proven but tied to
MCUboot's tree), Mbed TLS (large), research assembly for the M4 (not maintained).

## Decision
Monocypher 4.0.2 with its optional Ed25519 module: CC0 or BSD-2, under 2,000 lines, Cure53 audit of
3.1.1 (2020), about 45 ms per check on a Cortex-M4 in a third-party benchmark. Vendored unmodified
with SHA256SUMS; our own numbers replace the published ones at M3h (HIL-04).

## Size fallback, in order
1. Build production without the UART transport (`TSN_UART_TRANSPORT=OFF`).
2. `-Os` and `--gc-sections` to drop X25519 and BLAKE2b objects.
3. Last resort: grow into S2 and move the metadata, which changes the shared layout and must be
   raised with every repo first.
