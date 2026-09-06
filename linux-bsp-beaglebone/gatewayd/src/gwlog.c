/* SPDX-License-Identifier: Apache-2.0 */
#include "gwlog.h"

#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static const char *g_ident = "gatewayd";
static uint64_t (*g_now)(void);
static int g_journal = -2; /* -2 not tried, -1 unavailable */
static uint64_t g_suppressed;

static struct {
	char code[24];
	uint64_t window_start;
	unsigned int count;
	unsigned int dropped;
} g_rl[GWLOG_CODES];

void gwlog_init(const char *ident, uint64_t (*now_ns)(void))
{
	g_ident = ident;
	g_now = now_ns;
}

uint64_t gwlog_suppressed_total(void)
{
	return g_suppressed;
}

static int journal_fd(void)
{
	if (g_journal == -2 && getenv("GW_LOG_STDERR")) {
		g_journal = -1; /* tests and debugging: never the machine's journal */
	} else if (g_journal == -2) {
		struct sockaddr_un a = {.sun_family = AF_UNIX};
		int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);

		strncpy(a.sun_path, "/run/systemd/journal/socket", sizeof(a.sun_path) - 1);
		if (fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0) {
			g_journal = fd;
		} else {
			if (fd >= 0)
				close(fd);
			g_journal = -1;
		}
	}
	return g_journal;
}

/* Returns the number of earlier messages dropped (to report), or -1 to
 * drop this one. */
static int rate_limit(const char *code)
{
	uint64_t now = g_now ? g_now() : 0;
	int slot = -1;

	for (int i = 0; i < GWLOG_CODES; i++) {
		if (strncmp(g_rl[i].code, code, sizeof(g_rl[i].code) - 1) == 0) {
			slot = i;
			break;
		}
		if (slot < 0 && g_rl[i].code[0] == '\0')
			slot = i;
	}
	if (slot < 0)
		return 0; /* table full: never silence an unseen code */
	if (g_rl[slot].code[0] == '\0') {
		snprintf(g_rl[slot].code, sizeof(g_rl[slot].code), "%s", code);
		g_rl[slot].window_start = now;
	}
	if (now - g_rl[slot].window_start >= (uint64_t)GWLOG_WINDOW_S * 1000000000u) {
		g_rl[slot].window_start = now;
		g_rl[slot].count = 0;
	}
	if (++g_rl[slot].count > GWLOG_BURST) {
		g_rl[slot].dropped++;
		g_suppressed++;
		return -1;
	}
	{
		int d = (int)g_rl[slot].dropped;

		g_rl[slot].dropped = 0;
		return d;
	}
}

void gwlog(enum gwlog_prio prio, int node, const char *subsys, const char *code, const char *fmt,
	   ...)
{
	char msg[512];
	va_list ap;
	int dropped = rate_limit(code);
	int fd;

	if (dropped < 0)
		return;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	fd = journal_fd();
	if (fd >= 0) {
		char buf[1024];
		int n = snprintf(buf, sizeof(buf),
				 "PRIORITY=%d\nSYSLOG_IDENTIFIER=%s\nMESSAGE=%s%s\n"
				 "NODE=%d\nSUBSYS=%s\nCODE=%s\nSUPPRESSED=%d\n",
				 (int)prio, g_ident, msg,
				 dropped ? " (after suppressed repeats)" : "", node, subsys, code,
				 dropped);

		if (n > 0 &&
		    send(fd, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1),
			 MSG_NOSIGNAL) >= 0)
			return;
	}
	fprintf(stderr, "<%d>%s: [%s %s node=%d] %s%s\n", (int)prio, g_ident, subsys, code, node,
		msg, dropped ? " (after suppressed repeats)" : "");
}

int gw_sd_notify(const char *state)
{
	const char *path = getenv("NOTIFY_SOCKET");
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	socklen_t alen;
	int fd, rc;

	if (!path || !path[0])
		return 0;
	if (strlen(path) >= sizeof(a.sun_path))
		return -EINVAL;
	memcpy(a.sun_path, path, strlen(path));
	if (a.sun_path[0] == '@')
		a.sun_path[0] = '\0'; /* abstract namespace */
	alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + strlen(path));
	fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -errno;
	rc = sendto(fd, state, strlen(state), MSG_NOSIGNAL, (struct sockaddr *)&a, alen) < 0
		     ? -errno
		     : 1;
	close(fd);
	return rc;
}

uint64_t gw_sd_watchdog_usec(void)
{
	const char *s = getenv("WATCHDOG_USEC");

	return s ? strtoull(s, NULL, 10) : 0;
}
