# ADR-014: The SPSC ring buffer lives in bsp/core

Status: accepted

## Context
The spec lists `services/ring`, but the UART and CAN drivers need the ring, and drivers may not include services (section 5.2).

## Decision
`bm_ring` is a leaf utility with no hardware access in `bsp/core`, usable by every layer.

## Alternatives
Duplicate a ring in each driver; relax the layer rule.

## Consequences
The layer check stays strict. UT-RING-01 tests it like any service.
