# ADR-0007: gatewayd is one process with an epoll event loop

- Status: Accepted
- Date: 
- Spec: section 5.5 ADR-07, requirements GW-SYS-01 to GW-SYS-05, GW-UDS-09

## Context

gatewayd handles a CAN_RAW telemetry socket, one CAN_ISOTP socket per node
under update (up to two), the AS7341 IIO buffer and event descriptors, the
MQTT socket, UDS timeouts and TesterPresent, signals, and a Unix control
socket for `gwctl`. Each node update is a state machine that waits on
responses and timers.

## Decision

One process, one `epoll` loop (`gatewayd/src/loop.c`):

- every descriptor is registered with a callback;
- all timers are served from a single `timerfd`;
- each callback is timed into a histogram that `gwctl status` reports, so
  the 20 ms bound of GW-SYS-03 is measured, not assumed;
- each update is a state machine (`updater.c`) that arms one timer per
  state and is advanced by events (see `docs/uds-tester.md`);
- SQLite writes are batched into one transaction per flush (ADR-0008).

## Implementation notes that go beyond the spec

- **No libsystemd.** Logging speaks journald's native protocol on
  `/run/systemd/journal/socket`, and readiness and watchdog pings are sent
  as `sd_notify` datagrams to `$NOTIFY_SOCKET` directly
  (`gatewayd/src/gwlog.c`). Fields `NODE=`, `SUBSYS=` and `CODE=` are sent,
  rate-limited per code. The spec named `sd_journal_send`; the protocol is
  the same, and the image does not need libsystemd linked into the daemon.
- **When a request has been sent.** A non-blocking ISO-TP `write()` of a
  multi-frame PDU returns when the kernel has queued it. The UDS client
  adds `EPOLLOUT` to the interest set and starts P2 only when the kernel
  reports the transmit state idle, which is after the last consecutive
  frame (Linux 7.3.4 `net/can/isotp.c`, `isotp_poll()`).
- **The MQTT socket** joins the epoll set through `mosquitto_socket()`;
  events wait in a bounded queue while the broker is away (UP-MQ-07).
- **Root helper for IIO.** `gw-iio-setup` configures the AS7341 buffer as
  root, so gatewayd keeps `/sys` read-only under `ProtectSystem=strict`.

## Alternatives considered

- A thread per update and per subsystem with blocking calls: simpler to
  write, but the store and node table then need locks, and timeouts become
  cancellation problems.
- An external event library (libuv, libevent): another dependency for what
  `epoll` and `timerfd` already give.

## Consequences

- No callback may block. Store flushes run inside the loop; if a measured
  stall exceeds 20 ms, the store moves to a single writer thread fed by a
  pipe, recorded in a new ADR. No stall has been measured yet: the loop
  histogram exists, the measurement on the board (T-HIL-28, T-FI-10) is
  pending hardware.
- The event loop, timer ordering and histogram are covered by T-HOST-08,
  and the whole updater by T-HOST-11 to T-HOST-17 on a fake clock; these
  pass on the host under ASan and UBSan.

## References

- Spec 04, sections 5.5 (ADR-07), 6.9 and 6.10.
- `gatewayd/src/loop.c`, `uds_client.c`, `gwlog.c`, `main.c`.
