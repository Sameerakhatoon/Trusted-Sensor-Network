# ADR-005: Crash records go to backup SRAM first, flash later

Status: accepted

## Context
The F407 flash is one bank: an erase stalls every fetch for up to 2 s for a 128 KB sector (DS8626 Table 40).

## Decision
The fault handler writes only to backup SRAM; the next normal boot copies a valid record into the flash crash ring in sector 4 and marks the backup copy consumed.

## Alternatives
Write flash from the fault handler; keep records only in `.noinit` SRAM.

## Consequences
A crash followed by a power loss before the next boot loses that record (VBAT is tied to VDD on the Discovery). Every reset is survived.

The copy into the ring only marks the backup record consumed once it is stored, so a failed store is retried at the next boot (v0.9.2).

## The ring when it is full (v0.9.3)
Sector 4 is one 64 KB sector holding 64 slots of 1 KB, and it can only be erased as a whole. The intent is that the oldest records are dropped and the newest survive. When no slot is free, `bm_diag_init()` copies the newest 8 valid records (`BM_CRASH_RING_KEEP`) into a static RAM buffer of 8 slots (3.4 KB of `.bss`), erases the sector, writes the 8 back into slots 0 to 7 and then stores the new record in slot 8. This runs at boot from normal context, never from the fault path, so the buffer and the erase are safe there.

Each slot is written body first and commit word last, and a slot without its commit word is skipped when reading, so the ring is valid at every instant. A power cut (or reset) between the erase and the end of the rewrite loses the kept records that were not yet written back; this is accepted. The record being stored is not lost, because it is marked consumed only after it is in the ring. UT-FLT-04 checks the wrap on the host; FI-FLT-09 cuts the rewrite part way, on the host through an injected flash error and on the bench through a reset at a breakpoint, and checks that every remaining record reads back valid.

Alternatives considered: a second sector used as a ping-pong copy (costs another 64 KB or 128 KB of flash that repos 2 and 3 need); keeping all 64 records in RAM across the erase (64 KB of RAM).
