/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Structured logging to journald and sd_notify (GW-SYS-01, GW-SYS-05).
 *
 * Both speak the documented native protocols directly instead of linking
 * libsystemd: sd_notify is one datagram of KEY=VALUE lines to
 * $NOTIFY_SOCKET (sd_notify(3)); the journal accepts KEY=VALUE lines on
 * /run/systemd/journal/socket (systemd.journal-fields(7), "native
 * protocol"). Each log line carries NODE=, SUBSYS= and CODE=. Messages of
 * one CODE are rate-limited: at most GWLOG_BURST per GWLOG_WINDOW_S, and
 * the number suppressed is reported with the next one let through.
 * Without journald (host tests, a terminal) lines go to stderr.
 */
#ifndef GW_GWLOG_H
#define GW_GWLOG_H

#include <stdint.h>

#define GWLOG_BURST 10
#define GWLOG_WINDOW_S 10
#define GWLOG_CODES 64

enum gwlog_prio {
	GWLOG_ERR = 3,
	GWLOG_WARNING = 4,
	GWLOG_NOTICE = 5,
	GWLOG_INFO = 6,
	GWLOG_DEBUG = 7
};

void gwlog_init(const char *ident, uint64_t (*now_ns)(void));
void gwlog(enum gwlog_prio prio, int node, const char *subsys, const char *code, const char *fmt,
	   ...) __attribute__((format(printf, 5, 6)));
uint64_t gwlog_suppressed_total(void);

/* sd_notify("READY=1"), ("WATCHDOG=1"), ("STATUS=..."); no-op without
 * NOTIFY_SOCKET. Returns 1 if sent, 0 if no socket, < 0 on error. */
int gw_sd_notify(const char *state);
/* Watchdog period from $WATCHDOG_USEC, 0 if unset. */
uint64_t gw_sd_watchdog_usec(void);

#endif /* GW_GWLOG_H */
