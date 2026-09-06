/* SPDX-License-Identifier: Apache-2.0 */
#include "loop.h"

#include <errno.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

uint64_t loop_clock_monotonic(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static void timer_fd_cb(void *ctx, uint32_t events);

int loop_init(struct loop *l, loop_clock_fn now)
{
	memset(l, 0, sizeof(*l));
	l->now = now ? now : loop_clock_monotonic;
	l->next_id = 1;
	for (int i = 0; i < LOOP_MAX_FDS; i++)
		l->fds[i].fd = -1;
	l->epfd = epoll_create1(EPOLL_CLOEXEC);
	if (l->epfd < 0)
		return -errno;
	l->tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
	if (l->tfd < 0) {
		int e = -errno;

		close(l->epfd);
		return e;
	}
	return loop_add_fd(l, l->tfd, EPOLLIN, timer_fd_cb, l);
}

void loop_close(struct loop *l)
{
	if (l->tfd >= 0)
		close(l->tfd);
	if (l->epfd >= 0)
		close(l->epfd);
	l->tfd = -1;
	l->epfd = -1;
}

int loop_add_fd(struct loop *l, int fd, uint32_t events, loop_fd_cb cb, void *ctx)
{
	struct epoll_event ev = {.events = events};

	for (int i = 0; i < LOOP_MAX_FDS; i++) {
		if (l->fds[i].fd >= 0)
			continue;
		ev.data.u32 = (uint32_t)i;
		if (epoll_ctl(l->epfd, EPOLL_CTL_ADD, fd, &ev) < 0)
			return -errno;
		l->fds[i].fd = fd;
		l->fds[i].cb = cb;
		l->fds[i].ctx = ctx;
		return 0;
	}
	return -ENOSPC;
}

int loop_mod_fd(struct loop *l, int fd, uint32_t events)
{
	for (int i = 0; i < LOOP_MAX_FDS; i++) {
		if (l->fds[i].fd == fd) {
			struct epoll_event ev = {.events = events, .data.u32 = (uint32_t)i};

			return epoll_ctl(l->epfd, EPOLL_CTL_MOD, fd, &ev) < 0 ? -errno : 0;
		}
	}
	return -ENOENT;
}

void loop_del_fd(struct loop *l, int fd)
{
	for (int i = 0; i < LOOP_MAX_FDS; i++) {
		if (l->fds[i].fd == fd) {
			(void)epoll_ctl(l->epfd, EPOLL_CTL_DEL, fd, NULL);
			l->fds[i].fd = -1;
		}
	}
}

/* Program the timerfd for the earliest active deadline. */
static void rearm(struct loop *l)
{
	uint64_t earliest = UINT64_MAX;
	struct itimerspec its;

	for (int i = 0; i < LOOP_MAX_TIMERS; i++)
		if (l->timers[i].active && l->timers[i].deadline_ns < earliest)
			earliest = l->timers[i].deadline_ns;
	memset(&its, 0, sizeof(its));
	if (earliest != UINT64_MAX) {
		if (earliest == 0)
			earliest = 1; /* 0 would disarm the timerfd */
		its.it_value.tv_sec = (time_t)(earliest / 1000000000u);
		its.it_value.tv_nsec = (long)(earliest % 1000000000u);
	}
	if (l->tfd >= 0)
		(void)timerfd_settime(l->tfd, TFD_TIMER_ABSTIME, &its, NULL);
}

int loop_timer_add(struct loop *l, uint64_t delay_ns, uint64_t period_ns, loop_timer_cb cb,
		   void *ctx)
{
	for (int i = 0; i < LOOP_MAX_TIMERS; i++) {
		struct loop_timer *t = &l->timers[i];

		if (t->active)
			continue;
		t->active = true;
		t->deadline_ns = l->now() + delay_ns;
		t->period_ns = period_ns;
		t->cb = cb;
		t->ctx = ctx;
		t->id = l->next_id++;
		if (l->next_id == 0 || l->next_id > 0x7FFFFFFFu)
			l->next_id = 1;
		rearm(l);
		return (int)t->id;
	}
	return -ENOSPC;
}

void loop_timer_cancel(struct loop *l, int id)
{
	if (id <= 0)
		return;
	for (int i = 0; i < LOOP_MAX_TIMERS; i++) {
		if (l->timers[i].active && l->timers[i].id == (unsigned int)id) {
			l->timers[i].active = false;
			rearm(l);
			return;
		}
	}
}

void loop_account(struct loop *l, uint64_t ns)
{
	static const uint64_t edges_us[LOOP_HIST_BUCKETS - 1] = {100,	1000,  2000, 5000,
								 10000, 20000, 50000};
	unsigned int b = 0;

	while (b < LOOP_HIST_BUCKETS - 1 && ns >= edges_us[b] * 1000u)
		b++;
	l->stats.hist[b]++;
	l->stats.callbacks++;
	if (ns > l->stats.max_ns)
		l->stats.max_ns = ns;
}

int loop_run_timers(struct loop *l)
{
	int ran = 0;

	for (;;) {
		uint64_t now = l->now();
		struct loop_timer *due = NULL;

		for (int i = 0; i < LOOP_MAX_TIMERS; i++) {
			struct loop_timer *t = &l->timers[i];

			if (t->active && t->deadline_ns <= now &&
			    (due == NULL || t->deadline_ns < due->deadline_ns))
				due = t;
		}
		if (due == NULL)
			break;
		{
			loop_timer_cb cb = due->cb;
			void *ctx = due->ctx;
			uint64_t t0;

			if (due->period_ns != 0) {
				/* Skip missed periods instead of bursting. */
				do
					due->deadline_ns += due->period_ns;
				while (due->deadline_ns <= now);
			} else {
				due->active = false;
			}
			t0 = l->now();
			cb(ctx);
			loop_account(l, l->now() - t0);
		}
		ran++;
		if (ran > 4 * LOOP_MAX_TIMERS)
			break; /* a timer re-adding itself at zero delay */
	}
	rearm(l);
	return ran;
}

static void timer_fd_cb(void *ctx, uint32_t events)
{
	struct loop *l = ctx;
	uint64_t expirations;

	(void)events;
	while (read(l->tfd, &expirations, sizeof(expirations)) > 0) {
	}
	(void)loop_run_timers(l);
}

int loop_run(struct loop *l)
{
	struct epoll_event evs[16];

	l->stop = false;
	while (!l->stop) {
		int n = epoll_wait(l->epfd, evs, 16, -1);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		for (int i = 0; i < n && !l->stop; i++) {
			uint32_t slot = evs[i].data.u32;
			uint64_t t0;

			if (slot >= LOOP_MAX_FDS || l->fds[slot].fd < 0)
				continue;
			t0 = l->now();
			l->fds[slot].cb(l->fds[slot].ctx, evs[i].events);
			if (l->fds[slot].fd != l->tfd)
				loop_account(l, l->now() - t0);
		}
	}
	return 0;
}

void loop_stop(struct loop *l)
{
	l->stop = true;
}
