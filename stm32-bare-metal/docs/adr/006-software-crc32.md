# ADR-006: CRC-32/ISO-HDLC in software for frames and records

Status: accepted

## Context
The F4 CRC unit computes CRC-32/MPEG-2 on 32-bit words (no reflection, no final XOR), unlike `zlib.crc32` on the host.

## Decision
Frames and crash records use software CRC-32/ISO-HDLC (check value 0xCBF43926); the hardware unit is used for word-aligned bulk checks (check value 0x0376E6E7).

## Alternatives
Hardware CRC everywhere with an MPEG-2 implementation on the host; CRC-16.

## Consequences
The host side is one library call; both check values are tested (UT-CRC-01, UT-CRC-02).
