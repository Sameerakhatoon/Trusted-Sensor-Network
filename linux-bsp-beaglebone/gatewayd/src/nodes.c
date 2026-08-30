/* SPDX-License-Identifier: Apache-2.0 */
#include "nodes.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SIGNALS 16

static const struct can_msg_def *heartbeat_def(void)
{
	for (size_t i = 0; i < can_n_msgs; i++)
		if (strcmp(can_msgs[i].name, NODES_HEARTBEAT_MSG) == 0)
			return &can_msgs[i];
	return NULL;
}

int nodes_init(struct nodes *ns, nodes_event_cb ev, nodes_sample_cb sample, void *ctx)
{
	const struct can_msg_def *hb = heartbeat_def();

	memset(ns, 0, sizeof(*ns));
	ns->on_event = ev;
	ns->on_sample = sample;
	ns->ctx = ctx;
	ns->heartbeat_period_ms = (hb && hb->period_ms) ? hb->period_ms : 1000u;
	for (int i = 1; i <= NODES_MAX; i++) {
		ns->n[i].e2e = calloc(can_n_msgs, sizeof(struct e2e_state));
		if (!ns->n[i].e2e) {
			nodes_free(ns);
			return -ENOMEM;
		}
	}
	return 0;
}

void nodes_free(struct nodes *ns)
{
	for (int i = 0; i <= NODES_MAX; i++) {
		free(ns->n[i].e2e);
		ns->n[i].e2e = NULL;
	}
}

static void count_unknown(struct nodes *ns, uint32_t id)
{
	for (int i = 0; i < NODES_UNKNOWN_IDS; i++) {
		if (ns->unknown[i].count != 0 && ns->unknown[i].can_id == id) {
			ns->unknown[i].count++;
			return;
		}
	}
	for (int i = 0; i < NODES_UNKNOWN_IDS; i++) {
		if (ns->unknown[i].count == 0) {
			ns->unknown[i].can_id = id;
			ns->unknown[i].count = 1;
			return;
		}
	}
	ns->unknown_overflow++;
}

uint32_t nodes_unknown_count(const struct nodes *ns, uint32_t can_id)
{
	for (int i = 0; i < NODES_UNKNOWN_IDS; i++)
		if (ns->unknown[i].count != 0 && ns->unknown[i].can_id == can_id)
			return ns->unknown[i].count;
	return 0;
}

static void set_live(struct nodes *ns, uint8_t node, enum node_liveness to)
{
	enum node_liveness from = ns->n[node].live;

	if (from == to)
		return;
	ns->n[node].live = to;
	if (ns->on_event)
		ns->on_event(ns->ctx, node, from, to);
}

void nodes_rx(struct nodes *ns, const struct gw_frame *f, uint64_t ts_ns)
{
	nodes_rx_at(ns, f, ts_ns, ts_ns);
}

void nodes_rx_at(struct nodes *ns, const struct gw_frame *f, uint64_t mono_ns, uint64_t wall_ns)
{
	uint8_t node = 0;
	const struct can_msg_def *def = can_table_lookup(f->can_id, &node);
	double v[MAX_SIGNALS];
	struct node_info *ni;
	int n;

	if (!def || !def->from_node || node < 1 || node > NODES_MAX) {
		count_unknown(ns, f->can_id); /* GW-TEL-02 */
		return;
	}
	ni = &ns->n[node];
	n = decode_frame(def, f, v, MAX_SIGNALS);
	if (n < 0) {
		ni->dlc_errors++; /* wrong DLC: counted and dropped */
		return;
	}
	if (def->e2e) {
		switch (e2e_check(&ni->e2e[def - can_msgs], f)) {
		case E2E_BAD_CRC:
			ni->e2e_bad_crc++; /* GW-TEL-03: dropped */
			return;
		case E2E_SKIPPED: ni->e2e_skipped++; break;
		case E2E_REPEATED: ni->e2e_repeated++; return; /* a repeat carries no new data */
		default: break;
		}
	}
	ni->frames++;
	ni->last_frame_ns = mono_ns;
	if (strcmp(def->name, NODES_HEARTBEAT_MSG) == 0) {
		for (size_t i = 0; i < def->n_signals; i++) {
			const char *s = def->signals[i].name;

			if (strcmp(s, "node_state") == 0)
				ni->node_state = (uint8_t)v[i];
			else if (strcmp(s, "active_slot") == 0)
				ni->active_slot = (uint8_t)v[i];
			else if (strcmp(s, "trial_boot") == 0)
				ni->trial_boot = v[i] != 0.0;
			else if (strcmp(s, "confirmed") == 0)
				ni->confirmed = v[i] != 0.0;
		}
		ni->status_count++;
		ni->last_seen_ns = mono_ns;
		set_live(ns, node, NODE_ONLINE);
	}
	if (ns->on_sample)
		ns->on_sample(ns->ctx, node, def, v, wall_ns);
}

void nodes_tick(struct nodes *ns, uint64_t now_ns)
{
	uint64_t period = (uint64_t)ns->heartbeat_period_ms * 1000000u;

	for (uint8_t i = 1; i <= NODES_MAX; i++) {
		const struct node_info *ni = &ns->n[i];
		uint64_t age;

		if (ni->live == NODE_UNSEEN || now_ns < ni->last_seen_ns)
			continue;
		age = now_ns - ni->last_seen_ns;
		if (age >= NODES_OFFLINE_PERIODS * period)
			set_live(ns, i, NODE_OFFLINE);
		else if (age >= NODES_STALE_PERIODS * period)
			set_live(ns, i, NODE_STALE);
	}
}

const char *node_liveness_name(enum node_liveness l)
{
	switch (l) {
	case NODE_ONLINE: return "online";
	case NODE_STALE: return "stale";
	case NODE_OFFLINE: return "offline";
	default: return "unseen";
	}
}
