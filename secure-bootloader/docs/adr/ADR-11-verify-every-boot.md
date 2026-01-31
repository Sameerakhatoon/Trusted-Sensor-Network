# ADR-11: Verify the full image on every boot

Status: Accepted

## Decision
Every boot, not "verified once at install".

## Why
It costs a few hundred milliseconds (budget SB-PERF-01, measured at HIL-04) and catches flash bit rot
(no ECC on the F4 main array) and any write by a compromised application. FI-06 flips a bit in the
active image and expects a HASH rollback.
