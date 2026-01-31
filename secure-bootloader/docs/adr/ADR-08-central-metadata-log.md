# ADR-08: Separate log-structured metadata sectors, not slot trailers

Status: Accepted

## Decision
Boot state lives in S2 and S3 as an append-only log of 64-byte records with sequence numbers and
CRC-32, plus the CONFIG record (node number), instead of MCUboot-style trailers at the end of each
slot.

## Why
Fewer erases, one place to scan, a natural home for counters and configuration, and no writes inside
an executable slot after its image is verified. The compaction rule (erase only the sector that does
not hold the newest state, and carry the CONFIG record forward first) is proven by FI-01, including
the four-records-per-sector build that crosses several compactions in one lifecycle.
