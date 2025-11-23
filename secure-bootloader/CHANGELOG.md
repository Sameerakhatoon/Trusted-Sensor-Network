# Changelog

Format: Keep a Changelog. Versioning: semantic, with a MAJOR bump whenever the image format,
the boot state record or the UDS contract changes incompatibly. `hdr_version` of the image format
is separate (currently 1).

## [Unreleased]

## [0.1.0]

First published contracts, for repos 3 and 4. Verified on the host only.

### Added
- `lib/bootstate`: log-structured boot state store in S2/S3 with the CONFIG record (node number),
  API version 1; OTP thermometer counters for the production profile.
- `lib/image`: TSN1 header and TLV parser and the certificate chain verifier, with the reason codes
  of docs/image-format.md.
- `lib/crypto`: SHA-256 (FIPS 180-4) and the Ed25519 wrapper over Monocypher 4.0.2, which also
  rejects non-canonical encodings and small-order keys.
- `lib/transport`: zlib CRC-32, COBS, ISO-TP. `lib/uds`: the UDS server and programming services.
- `boot/`: the boot decision state machine, boot core, handoff checks and measured boot.
- `tools/tsnsign`: keygen, cert, sign, verify, inspect, bundle, roots, PKCS#11 signer; the key
  ceremony script.
- Tests: unit tests UT-01 to UT-43 (host part), FI-01 exhaustive power-cut campaign, FZ-01 to FZ-04,
  TOOL-01 to TOOL-06 (TOOL-04 pending the softhsm2 package), shared image vectors.
- Docs: threat model, ADR-01 to ADR-12, image format, UDS contract, requirements and traceability.
