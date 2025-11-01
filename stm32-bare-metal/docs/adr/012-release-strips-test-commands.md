# ADR-012: Test automation commands compiled out of release images

Status: accepted

## Context
The framed protocol can inject faults, write memory and drive pins.

## Decision
`BM_RELEASE=ON` removes those command handlers; BLD-REL-01 checks the release ELF has none of their symbols.

## Alternatives
Runtime enable flag.

## Consequences
Release images keep only GET_INFO, GET_CRASH, CLEAR_CRASH, LOG, PING, RESET and STATS.
