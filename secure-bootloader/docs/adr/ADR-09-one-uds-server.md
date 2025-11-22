# ADR-09: One UDS server, two links

Status: Accepted

## Decision
The UART link carries the same UDS PDUs as CAN, framed with COBS and a zlib CRC-32. One state
machine, one set of session, timing and NRC rules, one retry policy (the tester's P2 timeout), and the
development flow exercises the production code path. A separate ad hoc UART protocol would double
the attack surface.
