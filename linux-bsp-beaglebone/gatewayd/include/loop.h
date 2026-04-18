/* SPDX-License-Identifier: Apache-2.0 */
/*
 * One epoll event loop for the whole daemon (ADR-07, GW-SYS-03).
 * File descriptors and one-shot or periodic timers are registered with a
 * callback. Every callback is timed, and the durations go into a histogram
 * that gwctl status reports; a callback over 20 ms is a requirement breach.
 *
 * Timers are kept in a small array ordered by deadline and served from a
 * single timerfd, so adding a timer never costs a system call per timer.
 * Time comes from a clock function that tests replace.
 */
#ifndef GW_LOOP_H
#define GW_LOOP_H

#include <stdbool.h>
#include <stdint.h>

#define LOOP_MAX_FDS     32
#define LOOP_MAX_TIMERS  64
#define LOOP_HIST_BUCKETS 8   /* <0.1, <1, <2, <5, <10, <20, <50, >=50 ms */

typedef void (*loop_fd_cb)(void *ctx, uint32_t events);
typedef void (*loop_timer_cb)(void *ctx);
typedef uint64_t (*loop_clock_fn)(void);   /* monotonic ns */

struct loop_timer {
	bool active;
	uint64_t deadline_ns;
	uint64_t period_ns;    /* 0 = one shot */
	loop_timer_cb cb;
	void *ctx;
	unsigned int id;
};

struct loop_stats {
	uint64_t hist[LOOP_HIST_BUCKETS];
	uint64_t max_ns;
	uint64_t callbacks;
};

struct loop {
	int epfd;
	int tfd;
	bool stop;
	loop_clock_fn now;
	struct loop_timer timers[LOOP_MAX_TIMERS];
	unsigned int next_id;
	struct {
		int fd;
		loop_fd_cb cb;
		void *ctx;
	} fds[LOOP_MAX_FDS];
	struct loop_stats stats;
};

int loop_init(struct loop *l, loop_clock_fn now);
void loop_close(struct loop *l);

int loop_add_fd(struct loop *l, int fd, uint32_t events, loop_fd_cb cb, void *ctx);
int loop_mod_fd(struct loop *l, int fd, uint32_t events);
void loop_del_fd(struct loop *l, int fd);

/* Returns a timer id (> 0) or a negative errno. Cancelling id 0 or an
 * expired one-shot timer is harmless. */
int loop_timer_add(struct loop *l, uint64_t delay_ns, uint64_t period_ns,
		   loop_timer_cb cb, void *ctx);
void loop_timer_cancel(struct loop *l, int id);

/* Run every timer whose deadline has passed, in deadline order; returns the
 * number run. Used by loop_run and directly by host tests with a fake
 * clock. */
int loop_run_timers(struct loop *l);

/* Record one callback duration (also used by tests). */
void loop_account(struct loop *l, uint64_t ns);

/* Wait for and dispatch events until loop_stop. */
int loop_run(struct loop *l);
void loop_stop(struct loop *l);

uint64_t loop_clock_monotonic(void);

#endif /* GW_LOOP_H */
