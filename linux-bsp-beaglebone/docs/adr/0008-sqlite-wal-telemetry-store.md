# ADR-0008: Telemetry store in SQLite, WAL mode, on a separate /data partition

- Status: Accepted
- Date: 
- Spec: section 5.5 ADR-08, requirements GW-TEL-05, GW-TEL-06, OTA-AB-09

## Context

The gateway stores decoded samples from up to eight nodes, the AS7341
spectral samples, node events and update records. It must survive power
cuts and A/B updates, fit in 512 MB of RAM, and be queryable from `gwctl`.

## Decision

- SQLite with `PRAGMA journal_mode=WAL` and `PRAGMA synchronous=NORMAL`,
  set in `store_open()` (`gatewayd/src/store.c`).
- One transaction per flush, with the loop flushing once per second.
- A bounded RAM ring in front of the database keeps samples while the
  database is busy and drops the oldest beyond its capacity.
- Retention by row count (`max_rows` in `gatewayd.conf`, 5,000,000 by
  default): the oldest rows are deleted in a maintenance pass.
- Schema version in `PRAGMA user_version` (version 2, which adds
  `updates.reason`; a version 1 file is migrated on open).
- The database lives at `/data/gatewayd/telemetry.db`. `/data` is the fourth
  partition, outside both rootfs slots, so telemetry survives updates and
  rollbacks.

## Implementation notes beyond the spec

- At start, `PRAGMA integrity_check` runs; a corrupt file is renamed aside
  and a new one started, with an event stored.
- Rows of the `updates` table left `running` by a power cut are marked
  `interrupted` at the next start, and the nodes involved are reset
  (spec 6.10 failure modes, GW-UDS-08).

## Alternatives considered

- An append-only binary log: fast, but needs its own query tools.
- InfluxDB: too heavy for 512 MB.
- CSV: no power-loss story.

## Consequences

- `synchronous=NORMAL` in WAL mode can lose the last committed transactions
  on power loss but does not corrupt the database. With one transaction per
  second that bounds the loss at about one second of samples (GW-TEL-05).
  This is the design claim; it is proven only by T-FI-05: written for QEMU
  (kill QEMU during writes on a persistent disk image, not yet run) and for
  the board with the USB relay (pending hardware). An emulated disk image
  does not tear like an SD card, so only the board run counts for the SD
  card itself (`docs/emulator-vs-hardware.md`).
- Store batching, retention, schema migration and the corrupt-file path are
  covered by T-HOST-06 (including a deliberately corrupted database file);
  they pass on the host under ASan and UBSan.
- If a flush ever stalls the loop beyond 20 ms, ADR-0007 says what changes.

## References

- Spec 04, sections 5.5 (ADR-08) and 6.9.
- SQLite documentation, "Write-Ahead Logging" and "PRAGMA synchronous".
