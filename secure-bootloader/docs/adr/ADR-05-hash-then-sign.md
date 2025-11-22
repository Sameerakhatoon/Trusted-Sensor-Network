# ADR-05: Hash, then sign the digest with domain separation

Status: Accepted

## Decision
Sign `"TSN1-IMG" || SHA256(header || payload || protected TLVs)` (40 bytes) with pure Ed25519.
Certificates sign `"TSN1-KC" || bytes 0x00..0x2F`; SecurityAccess signs `"TSN1-SA" || UID || seed`;
bundles sign `"TSN1-BND" || SHA256(manifest.json)`.

## Why
The digest doubles as the measured-boot measurement and the image identity in the metadata (8-byte
prefixes), an HSM signs 40 bytes instead of 384 KB (some PKCS#11 tokens cannot stream EdDSA input),
and the prefixes stop a signature from one context verifying in another.
