/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Node table: liveness from the NODE_STATUS heartbeat (GW-TEL-04), per-node
 * E2E and DLC counters (GW-TEL-02, GW-TEL-03), unknown-identifier counts,
 * and the last decoded values the control socket reports.
 */
#ifndef GW_NODES_H
#define GW_NODES_H

#include <stdbool.h>
#include <stdint.h>

#include "can_table.h"
#include "decode.h"

#define NODES_MAX 8
#define NODES_UNKNOWN_IDS 32
#define NODES_STALE_PERIODS 3
#define NODES_OFFLINE_PERIODS 10
#define NODES_HEARTBEAT_MSG "NODE_STATUS"

enum node_liveness { NODE_UNSEEN = 0, NODE_ONLINE, NODE_STALE, NODE_OFFLINE };

struct node_info {
	enum node_liveness live;
	uint64_t last_seen_ns;	/* last heartbeat */
	uint64_t last_frame_ns; /* any frame */
	uint64_t frames;
	uint32_t dlc_errors;
	uint32_t e2e_bad_crc;
	uint32_t e2e_skipped;
	uint32_t e2e_repeated;
	uint8_t node_state; /* NODE_STATUS.node_state */
	uint8_t active_slot;
	bool trial_boot;
	bool confirmed;
	uint32_t status_count; /* NODE_STATUS frames accepted so far */
	bool updating;	       /* set by the updater */
	struct e2e_state *e2e; /* one per message definition */
};

struct unknown_id {
	uint32_t can_id;
	uint32_t count;
};

/* Called on a liveness change; the store records it as an event. */
typedef void (*nodes_event_cb)(void *ctx, uint8_t node, enum node_liveness from,
			       enum node_liveness to);
/* Called once per decoded frame. */
typedef void (*nodes_sample_cb)(void *ctx, uint8_t node, const struct can_msg_def *def,
				const double *values, uint64_t ts_ns);

struct nodes {
	struct node_info n[NODES_MAX + 1]; /* index = node number; 0 unused */
	struct unknown_id unknown[NODES_UNKNOWN_IDS];
	uint32_t unknown_overflow;
	uint32_t heartbeat_period_ms;
	nodes_event_cb on_event;
	nodes_sample_cb on_sample;
	void *ctx;
};

int nodes_init(struct nodes *ns, nodes_event_cb ev, nodes_sample_cb sample, void *ctx);
void nodes_free(struct nodes *ns);

/* Feed one received data frame (not an error frame), with two clocks:
 * mono_ns (CLOCK_MONOTONIC) times liveness, which nodes_tick() compares with
 * monotonic time; wall_ns (CLOCK_REALTIME, the kernel's SO_TIMESTAMP when
 * there is one) is the sample time handed to on_sample and stored. */
void nodes_rx_at(struct nodes *ns, const struct gw_frame *f, uint64_t mono_ns, uint64_t wall_ns);

/* nodes_rx_at() with one clock for both, for replays and tests. */
void nodes_rx(struct nodes *ns, const struct gw_frame *f, uint64_t ts_ns);

/* Advance liveness with the current time; call about once a second. */
void nodes_tick(struct nodes *ns, uint64_t now_ns);

uint32_t nodes_unknown_count(const struct nodes *ns, uint32_t can_id);
const char *node_liveness_name(enum node_liveness l);

#endif /* GW_NODES_H */
