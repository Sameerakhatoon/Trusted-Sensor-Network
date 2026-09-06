/* SPDX-License-Identifier: Apache-2.0 */
#include "quiet.h"

#include <string.h>

void bq_enter(struct bus_quiet *q, uint16_t timeout_s, uint64_t now_ns)
{
	unsigned int wakes = q->wakes;

	memset(q, 0, sizeof(*q));
	q->wakes = wakes;
	q->quiet = true;
	q->timeout_s = timeout_s;
	q->since_ns = now_ns;
}

void bq_wake(struct bus_quiet *q)
{
	if (q->quiet)
		q->wakes++;
	q->quiet = false;
	memset(q->reported_quiet, 0, sizeof(q->reported_quiet));
}

bool bq_on_status(struct bus_quiet *q, uint8_t node, uint8_t node_state)
{
	if (!q->quiet || node < 1 || node > NODES_MAX)
		return false;
	if (node_state == NODE_STATE_QUIET) {
		q->reported_quiet[node] = true;
		return false;
	}
	/* A node's last NODE_STATUS before it goes quiet still says RUNNING;
	 * only a node seen QUIET and now awake means the bus woke. */
	if (!q->reported_quiet[node])
		return false;
	bq_wake(q);
	return true;
}
