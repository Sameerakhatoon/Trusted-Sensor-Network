# ADR-02: One immutable stage, not stage 0 plus an updatable stage 1

Status: Accepted

## Context
Nordic's NSIB plus MCUboot model makes stage 1 updatable by verifying it from a tiny stage 0. Both
stages then need SHA-256 and Ed25519.

## Decision
A single immutable 32 KB bootloader.

## Consequences
Bugs in it cannot be fixed in the field (NG-1). Mitigations: small code, a MISRA subset, fuzzed
parsers (FZ-01 to FZ-04), the exhaustive FI-01 campaign, and a golden image so that application bugs
never need a bootloader change. Revisit if the 30,720-byte size gate is breached (ADR-04 fallback).
