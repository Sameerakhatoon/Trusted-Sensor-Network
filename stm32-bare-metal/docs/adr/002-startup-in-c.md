# ADR-002: Startup code in C, fault entry in assembly

Status: accepted

## Context
The reset path must set up a C environment; the fault path must not touch a stack that may be the cause of the fault.

## Decision
The vector table and `Reset_Handler` are C (the core loads MSP from vector 0 before any code runs). The fault stubs, `NMI_Handler` and the weak handler aliases are in `fault_entry.S`, because choosing MSP or PSP from EXC_RETURN bit 2, validating it and switching to the emergency stack must happen before a compiler prologue pushes anything.

## Alternatives
All assembly (the ST template style); all C with naked functions.

## Consequences
`Reset_Handler` writes CPACR before anything else and does not rely on `.data` or `.bss` before setting them up. GCC's `alias` attribute needs its target in the same translation unit, so the weak aliases moved into the assembly file (a bug found on the first build).
