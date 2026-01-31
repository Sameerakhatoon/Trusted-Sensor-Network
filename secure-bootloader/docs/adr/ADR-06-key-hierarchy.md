# ADR-06: Two-level key hierarchy: roots, then image-key certificates

Status: Accepted

## Decision
Three root public keys compiled into the bootloader (one active, two sealed backups at separate
sites). Each image carries a 112-byte certificate (KCRT) for its signing key, issued by a root, with
key usage (APP, GOLDEN, DIAG), a serial and a DEV flag. Revocation is by monotonic floors: a key
serial floor, and a root-revoked mask that a higher-index root may set for lower ones.

## Cost
A second Ed25519 check per boot.

## Why
It is the PKI model the author already operates (offline root CA, issuing CA, serials, revocation),
scaled down to what a 32 KB verifier can parse. A fixed binary layout replaces X.509 because a DER
parser in immutable code is a liability.
