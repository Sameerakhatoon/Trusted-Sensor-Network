# ADR-007: Interrupt-driven I2C state machine, not DMA

Status: accepted

## Context
The F4 I2C (v1) peripheral needs exact sequencing for 1-byte and 2-byte reads (RM0090 master receiver procedures).

## Decision
Event and error interrupts drive a state machine at priority 5; deadlines are checked from the 1 ms time base.

## Alternatives
Polling; DMA with LAST.

## Consequences
The state machine is tested on the host against a simulation of the event flags before hardware.
