# ADR-009: PLL input at 2 MHz

Status: accepted

## Context
RM0090 recommends a 2 MHz VCO input to limit PLL jitter.

## Decision
HSE 8 MHz, M = 4, N = 168, P = 2, Q = 7: VCO input 2 MHz, VCO 336 MHz, SYSCLK 168 MHz, 48 MHz domain. The HSI fallback uses M = 8 for the same 2 MHz.

## Alternatives
M = 8 (1 MHz input, the tutorial value).

## Consequences
None negative.
