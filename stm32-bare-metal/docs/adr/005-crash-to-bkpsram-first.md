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
