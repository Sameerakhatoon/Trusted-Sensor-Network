/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Telemetry store: SQLite in WAL mode on /data (ADR-08).
 *
 * Samples are queued in a bounded RAM ring and written in one transaction
 * per flush (once a second, GW-TEL-05), so a power cut loses at most the
 * samples since the last commit and WAL keeps the file consistent. When
 * the database is busy or the disk is full, the ring keeps 60 s of samples
 * and then drops the oldest; store_health() reports how long writes have
 * failed. Events and update records are written straight away: they are
 * rare and matter more.
 */
#ifndef GW_STORE_H
#define GW_STORE_H

#include <stdbool.h>
#include <stdint.h>

/* 1: the first tables; 2: updates.reason */
#define STORE_SCHEMA_VERSION 2

struct store_sample {
	uint64_t ts_ns;
	uint8_t node;
	uint16_t signal_id;
	double value;
};

struct store_stats {
	uint64_t queued;
	uint64_t written;
	uint64_t dropped;
	uint64_t flushes;
	uint64_t failed_flushes;
	uint64_t deleted_by_retention;
	uint64_t first_failure_ns; /* 0 while writes succeed */
	bool recovered_corrupt;	   /* the file was moved aside at open */
};

struct sqlite3;

struct store {
	struct sqlite3 *db;
	char path[256];
	struct store_sample *ring;
	uint32_t ring_cap;
	uint32_t ring_head; /* next write */
	uint32_t ring_len;
	uint64_t max_rows;
	struct store_stats st;
};

/* path ":memory:" is allowed (host tests). ring_cap is the RAM bound in
 * samples; max_rows the retention bound of the samples table. */
int store_open(struct store *s, const char *path, uint32_t ring_cap, uint64_t max_rows,
	       uint64_t now_ns);
void store_close(struct store *s);

void store_queue_sample(struct store *s, uint64_t ts_ns, uint8_t node, uint16_t signal_id,
			double value);
/* Write the queued samples in one transaction. Returns the number written
 * or a negative error; on error the samples stay queued. */
int store_flush(struct store *s, uint64_t now_ns);
/* Delete the oldest samples beyond max_rows (maintenance pass, GW-TEL-06). */
int store_retention(struct store *s);

int store_event(struct store *s, uint64_t ts_ns, uint8_t node, const char *type,
		const char *detail);

/* updates table (GW-UDS-07, GW-UDS-10) */
int64_t store_update_begin(struct store *s, uint8_t node, const char *sha256_hex,
			   const char *version, uint32_t sec_counter, uint64_t ts_ns);
int store_update_finish(struct store *s, int64_t id, const char *result, int nrc, uint64_t ts_ns);
/* The same, with the human-readable reason for the result (schema 2). */
int store_update_finish_reason(struct store *s, int64_t id, const char *result, int nrc,
			       const char *reason, uint64_t ts_ns);
/* A finished row for an image rejected before any CAN traffic (stage 1,
 * GW-IMG-05): result "rejected", started and finished at ts_ns. */
int64_t store_update_rejected(struct store *s, uint8_t node, const char *sha256_hex,
			      const char *version, uint32_t sec_counter, const char *reason,
			      uint64_t ts_ns);
/* Mark rows left "running" by a crash or power cut as "interrupted" and
 * return how many there were; *node_mask gets bit n set for node n
 * (spec 6.10, gateway power cut). */
int store_update_mark_interrupted(struct store *s, uint64_t ts_ns, uint32_t *node_mask);

int store_node_upsert(struct store *s, uint8_t node, const char *state, uint64_t last_seen_ns,
		      const char *app_version, const char *active_slot, int64_t sec_counter);

/* Health: true if writes have failed for longer than limit_ns. */
bool store_unhealthy(const struct store *s, uint64_t now_ns, uint64_t limit_ns);

/* Count rows of a table (tests and gwctl). */
int64_t store_count(struct store *s, const char *table);

#endif /* GW_STORE_H */
