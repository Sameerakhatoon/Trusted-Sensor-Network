# ADR-008: bxCAN transmit in chronological order (TXFP = 1)

Status: accepted

## Context
With TXFP = 0, frames with equal identifiers leave in mailbox order, not request order; ISO-TP consecutive frames share one identifier.

## Decision
TXFP = 1 plus a software queue ordered by priority class.

## Alternatives
TXFP = 0 with one mailbox; abort and requeue.

## Consequences
A low-priority frame in a mailbox can delay a higher-priority one by up to three frame times; measured on hardware.
