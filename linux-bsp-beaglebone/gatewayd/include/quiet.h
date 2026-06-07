/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Bus-wide quiet mode (repo 3's RoutineControl 0xFF02; the coordinator's
 * decision). A quiet node wakes on any CAN frame: the wake source
 * is a falling edge on the CAN RX pin, and the first frame is lost while the
 * clocks restart, so the node cannot tell who woke it. Quiet is therefore a
 * property of the whole bus:
 *
 * - gwctl quiet [timeout]: 0xFF02 start to every online node, and the gateway
 *   stops all its own periodic transmissions (the heartbeat);
 * - gwctl wake: the heartbeat resumes; its first frame is the wake edge;
 * - a node whose own timeout expires wakes and sends NODE_STATUS, whose edge
 *   wakes the others; once a node that reported QUIET reports any other
 *   state, the gateway resumes too.
 *
 * This file holds only that state, so it can be tested without a bus.
 */
#ifndef GW_QUIET_H
#define GW_QUIET_H

#include <stdbool.h>
#include <stdint.h>

#include "nodes.h"

#define NODE_STATE_QUIET 8 /* NODE_STATUS node_state (repo 3) */

struct bus_quiet {
	bool quiet;
	uint16_t timeout_s;  /* what the nodes were given (0 = until woken) */
	uint64_t since_ns;
	bool reported_quiet[NODES_MAX + 1];
	unsigned int wakes;  /* times the bus woke, for status */
};

void bq_enter(struct bus_quiet *q, uint16_t timeout_s, uint64_t now_ns);
/* gwctl wake */
void bq_wake(struct bus_quiet *q);
/* A NODE_STATUS was received. Returns true when it means the bus woke:
 * a node that had reported QUIET now reports another state. */
bool bq_on_status(struct bus_quiet *q, uint8_t node, uint8_t node_state);
/* Whether the gateway may transmit its periodic frames. */
static inline bool bq_may_transmit(const struct bus_quiet *q)
{
	return !q->quiet;
}

#endif /* GW_QUIET_H */
