# ADR-010: No newlib stdio; tokenized logs plus a tiny formatter

Status: accepted

## Context
newlib-nano printf costs several KB and pulls in malloc through `_sbrk`.

## Decision
Tokenized logs (format strings stay in the ELF) and a small integer-only formatter for the console. `_sbrk` stops at `__heap_limit`.

## Alternatives
newlib printf retargeted to the UART; a third-party printf.

## Consequences
The bootloader subset stays small (BLD-SIZE-02).
