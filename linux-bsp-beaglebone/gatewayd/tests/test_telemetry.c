/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T-HOST-03 (unknown IDs, DLC), T-HOST-05 (staleness, CAN error frames),
 * T-HOST-06 (store batching, retention, schema, corrupt file recovery).
 * Frames come from a candump -L style log replayed through the decoder.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "can_port.h"
#include "nodes.h"
#include "store.h"
#include "unity.h"

static struct nodes NS;
static int ev_count;
static enum node_liveness last_to;
static int samples;

static void on_ev(void *c, uint8_t n, enum node_liveness from, enum node_liveness to)
{
	(void)c; (void)n; (void)from;
	ev_count++;
	last_to = to;
}

static uint64_t last_sample_ts;

static void on_sample(void *c, uint8_t n, const struct can_msg_def *d, const double *v,
		      uint64_t ts)
{
	(void)c; (void)n; (void)d; (void)v;
	last_sample_ts = ts;
	samples++;
}

/* "(1.000000) can0 201#0100000000000000" -> frame */
static int parse_candump(const char *line, struct gw_frame *f, uint64_t *ts)
{
	double t;
	unsigned int id;
	char data[17] = "";
	int n;

	if (sscanf(line, "(%lf) %*s %x#%16[0-9A-Fa-f]%n", &t, &id, data, &n) < 2)
		return -1;
	f->can_id = id;
	f->dlc = (uint8_t)(strlen(data) / 2);
	if (f->dlc > 8)
		return -1; /* classic CAN only */
	memset(f->data, 0, 8);
	for (unsigned int i = 0; i < f->dlc; i++) {
		unsigned int b;

		sscanf(data + 2 * i, "%2x", &b);
		f->data[i] = (uint8_t)b;
	}
	*ts = (uint64_t)(t * 1e9);
	return 0;
}

/* NODE_STATUS for node n, sealed with its E2E counter */
static struct gw_frame status_frame(uint8_t node, uint8_t ctr)
{
	struct gw_frame f = { .can_id = 0x200u + node, .dlc = 8 };

	f.data[0] = 1;           /* RUNNING */
	f.data[1] = 0x01 | 0x04; /* slot B, confirmed */
	e2e_seal(&f, 0, ctr);
	return f;
}

void setUp(void)
{
	ev_count = 0;
	samples = 0;
	TEST_ASSERT_EQUAL_INT(0, nodes_init(&NS, on_ev, on_sample, NULL));
}

void tearDown(void)
{
	nodes_free(&NS);
}

/* T-HOST-03 */
static void test_unknown_and_bad_dlc(void)
{
	struct gw_frame f = { .can_id = 0x555, .dlc = 8 };
	struct gw_frame g = { .can_id = 0x181, .dlc = 5 };

	nodes_rx(&NS, &f, 1);
	nodes_rx(&NS, &f, 2);
	f.can_id = 0x209;   /* ENV of a node 9 that cannot exist */
	nodes_rx(&NS, &f, 3);
	nodes_rx(&NS, &g, 4);
	TEST_ASSERT_EQUAL_UINT32(2, nodes_unknown_count(&NS, 0x555));
	TEST_ASSERT_EQUAL_UINT32(1, nodes_unknown_count(&NS, 0x209));
	TEST_ASSERT_EQUAL_UINT32(1, NS.n[1].dlc_errors);
	TEST_ASSERT_EQUAL_INT(0, samples);
}

/* T-HOST-04 at the node level: bad CRC dropped, counters per node */
static void test_e2e_counted_per_node(void)
{
	struct gw_frame f = status_frame(2, 0);

	nodes_rx(&NS, &f, 1);
	f = status_frame(2, 1);
	f.data[3] ^= 1;
	nodes_rx(&NS, &f, 2);
	f = status_frame(2, 5);
	nodes_rx(&NS, &f, 3);
	TEST_ASSERT_EQUAL_UINT32(1, NS.n[2].e2e_bad_crc);
	TEST_ASSERT_EQUAL_UINT32(1, NS.n[2].e2e_skipped);
	TEST_ASSERT_EQUAL_UINT64(2, NS.n[2].frames);
	TEST_ASSERT_EQUAL_UINT8(1, NS.n[2].active_slot);
	TEST_ASSERT_TRUE(NS.n[2].confirmed);
	TEST_ASSERT_EQUAL_UINT64(0, NS.n[3].frames);
}

/* T-HOST-05: online, stale after 3 periods, offline after 10, back online */
static void test_liveness(void)
{
	const uint64_t s = 1000000000ull;
	struct gw_frame f = status_frame(1, 0);

	nodes_rx(&NS, &f, 10 * s);
	TEST_ASSERT_EQUAL_INT(NODE_ONLINE, NS.n[1].live);
	nodes_tick(&NS, 12 * s);
	TEST_ASSERT_EQUAL_INT(NODE_ONLINE, NS.n[1].live);
	nodes_tick(&NS, 13 * s);
	TEST_ASSERT_EQUAL_INT(NODE_STALE, NS.n[1].live);
	nodes_tick(&NS, 19 * s);
	TEST_ASSERT_EQUAL_INT(NODE_STALE, NS.n[1].live);
	nodes_tick(&NS, 20 * s);
	TEST_ASSERT_EQUAL_INT(NODE_OFFLINE, NS.n[1].live);
	f = status_frame(1, 1);
	nodes_rx(&NS, &f, 21 * s);
	TEST_ASSERT_EQUAL_INT(NODE_ONLINE, NS.n[1].live);
	TEST_ASSERT_EQUAL_INT(4, ev_count);   /* unseen->online->stale->offline->online */
	TEST_ASSERT_EQUAL_INT(NODE_UNSEEN, NS.n[4].live);
}

/* T-HOST-05: liveness runs on monotonic time and samples carry wall time.
 * With one timestamp for both, a kernel SO_TIMESTAMP (wall clock, far ahead
 * of monotonic) made "now < last_seen" true for ever, so a node never went
 * stale or offline; the fallback stored uptimes as sample times. */
static void test_liveness_and_sample_clocks(void)
{
	const uint64_t s = 1000000000ull;
	const uint64_t wall = 1795550877ull * s;
	struct gw_frame f = status_frame(1, 0);

	nodes_rx_at(&NS, &f, 10 * s, wall);
	TEST_ASSERT_EQUAL_INT(NODE_ONLINE, NS.n[1].live);
	TEST_ASSERT_EQUAL_UINT64(wall, last_sample_ts);
	TEST_ASSERT_EQUAL_UINT64(10 * s, NS.n[1].last_seen_ns);
	nodes_tick(&NS, 13 * s);
	TEST_ASSERT_EQUAL_INT(NODE_STALE, NS.n[1].live);
	nodes_tick(&NS, 20 * s);
	TEST_ASSERT_EQUAL_INT(NODE_OFFLINE, NS.n[1].live);
	f = status_frame(1, 1);
	nodes_rx_at(&NS, &f, 21 * s, wall + 11 * s);
	TEST_ASSERT_EQUAL_INT(NODE_ONLINE, NS.n[1].live);
	TEST_ASSERT_EQUAL_UINT64(wall + 11 * s, last_sample_ts);
}

/* T-HOST-05: replay a recorded log */
static void test_replay_candump_log(void)
{
	FILE *f = fopen(VECTORS "/node1.candump", "r");
	char line[128];
	int frames = 0;

	TEST_ASSERT_NOT_NULL(f);
	while (fgets(line, sizeof(line), f)) {
		struct gw_frame fr;
		uint64_t ts;

		if (parse_candump(line, &fr, &ts) < 0)
			continue;
		nodes_rx(&NS, &fr, ts);
		frames++;
	}
	fclose(f);
	TEST_ASSERT_GREATER_THAN(10, frames);
	TEST_ASSERT_EQUAL_INT(NODE_ONLINE, NS.n[1].live);
	TEST_ASSERT_EQUAL_UINT32(0, NS.n[1].e2e_bad_crc);
	TEST_ASSERT_GREATER_THAN(10, samples);
}

/* T-HOST-05: CAN error frames move the controller state */
static void test_can_error_frames(void)
{
	struct can_health h = { .state = CAN_CTRL_ERROR_ACTIVE };
	struct gw_frame f = { .can_id = GW_CAN_ERR_FLAG | 0x004u, .dlc = 8 };

	f.data[1] = 0x20;   /* CAN_ERR_CRTL_TX_PASSIVE */
	can_health_update(&h, &f);
	TEST_ASSERT_EQUAL_INT(CAN_CTRL_PASSIVE, h.state);
	f.can_id = GW_CAN_ERR_FLAG | 0x040u;   /* BUSOFF */
	can_health_update(&h, &f);
	TEST_ASSERT_EQUAL_INT(CAN_CTRL_BUS_OFF, h.state);
	TEST_ASSERT_EQUAL_UINT32(1, h.bus_off_events);
	f.can_id = GW_CAN_ERR_FLAG | 0x100u;   /* RESTARTED */
	can_health_update(&h, &f);
	TEST_ASSERT_EQUAL_INT(CAN_CTRL_ERROR_ACTIVE, h.state);
	f.can_id = GW_CAN_ERR_FLAG | 0x004u;
	f.data[1] = 0x01;   /* RX_OVERFLOW */
	can_health_update(&h, &f);
	TEST_ASSERT_EQUAL_UINT32(1, h.rx_overflows);
}

/* T-HOST-06: one transaction per flush, retention, schema version */
static void test_store_batching_and_retention(void)
{
	struct store s;

	TEST_ASSERT_EQUAL_INT(0, store_open(&s, ":memory:", 1000, 250, 1));
	for (int i = 0; i < 300; i++)
		store_queue_sample(&s, (uint64_t)i, 1, 12288, i * 0.5);
	TEST_ASSERT_EQUAL_INT64(0, store_count(&s, "samples"));   /* nothing before flush */
	TEST_ASSERT_EQUAL_INT(300, store_flush(&s, 1));
	TEST_ASSERT_EQUAL_UINT64(1, s.st.flushes);
	TEST_ASSERT_EQUAL_INT64(300, store_count(&s, "samples"));
	TEST_ASSERT_EQUAL_INT(50, store_retention(&s));
	TEST_ASSERT_EQUAL_INT64(250, store_count(&s, "samples"));
	TEST_ASSERT_EQUAL_INT(0, store_flush(&s, 2));
	store_close(&s);
}

static void test_store_ring_bound(void)
{
	struct store s;

	TEST_ASSERT_EQUAL_INT(0, store_open(&s, ":memory:", 10, 0, 1));
	for (int i = 0; i < 25; i++)
		store_queue_sample(&s, (uint64_t)i, 1, 1, i);
	TEST_ASSERT_EQUAL_UINT64(15, s.st.dropped);   /* oldest dropped */
	TEST_ASSERT_EQUAL_INT(10, store_flush(&s, 1));
	store_close(&s);
}

static void test_store_updates_and_interrupted(void)
{
	struct store s;
	uint32_t mask;
	int64_t id;

	TEST_ASSERT_EQUAL_INT(0, store_open(&s, ":memory:", 10, 0, 1));
	id = store_update_begin(&s, 3, "ab", "1.3.0", 6, 10);
	TEST_ASSERT_GREATER_THAN(0, id);
	(void)store_update_begin(&s, 5, "cd", "1.3.0", 6, 11);
	TEST_ASSERT_EQUAL_INT(0, store_update_finish(&s, id, "success", 0, 20));
	TEST_ASSERT_EQUAL_INT(1, store_update_mark_interrupted(&s, 30, &mask));
	TEST_ASSERT_EQUAL_HEX32(1u << 5, mask);
	TEST_ASSERT_EQUAL_INT(0, store_event(&s, 1, 0, "tamper", "x"));
	TEST_ASSERT_EQUAL_INT64(1, store_count(&s, "events"));
	TEST_ASSERT_EQUAL_INT(0, store_node_upsert(&s, 1, "online", 5, "1.2.0", "A", 5));
	TEST_ASSERT_EQUAL_INT(0, store_node_upsert(&s, 1, "stale", 6, NULL, NULL, -1));
	TEST_ASSERT_EQUAL_INT64(1, store_count(&s, "nodes"));
	store_close(&s);
}

/* Spec 6.9: a corrupt file is moved aside and a new database started */
static void test_store_corrupt_file_recovered(void)
{
	char path[] = "/tmp/gw-store-XXXXXX";
	int fd = mkstemp(path);
	struct store s;
	char junk[8192];

	TEST_ASSERT_GREATER_OR_EQUAL(0, fd);
	memcpy(junk, "SQLite format 3", 16);
	memset(junk + 16, 0x5A, sizeof(junk) - 16);
	TEST_ASSERT_EQUAL_INT((int)sizeof(junk), (int)write(fd, junk, sizeof(junk)));
	close(fd);
	TEST_ASSERT_EQUAL_INT(0, store_open(&s, path, 10, 0, 42000000000ull));
	TEST_ASSERT_TRUE(s.st.recovered_corrupt);
	TEST_ASSERT_EQUAL_INT64(1, store_count(&s, "events"));
	store_close(&s);
	{
		char aside[64];

		snprintf(aside, sizeof(aside), "%s.corrupt-42", path);
		TEST_ASSERT_EQUAL_INT(0, access(aside, F_OK));
		unlink(aside);
	}
	unlink(path);
	{
		char wal[64];

		snprintf(wal, sizeof(wal), "%s-wal", path);
		unlink(wal);
		snprintf(wal, sizeof(wal), "%s-shm", path);
		unlink(wal);
	}
}

int main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_unknown_and_bad_dlc);
	RUN_TEST(test_e2e_counted_per_node);
	RUN_TEST(test_liveness);
	RUN_TEST(test_liveness_and_sample_clocks);
	RUN_TEST(test_replay_candump_log);
	RUN_TEST(test_can_error_frames);
	RUN_TEST(test_store_batching_and_retention);
	RUN_TEST(test_store_ring_bound);
	RUN_TEST(test_store_updates_and_interrupted);
	RUN_TEST(test_store_corrupt_file_recovered);
	return UNITY_END();
}
