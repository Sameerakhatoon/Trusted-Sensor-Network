# ADR-003: Own device register header, cross-checked against the SVD

Status: accepted

## Context
ST's `stm32f407xx.h` is vendor code. The brief allows only CMSIS-Core.

## Decision
Register structs are hand-written from RM0090 with `_Static_assert(offsetof(...))` on the registers that matter, and `tools/svdcheck.py` compares every offset and documented reset value against ST's SVD, used as test data only.

## Alternatives
Use ST's header; generate one from the SVD.

## Consequences
Every register touched was looked up. Typos are caught by the static asserts and by BLD-SVD-01.
