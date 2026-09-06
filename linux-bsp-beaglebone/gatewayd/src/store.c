/* SPDX-License-Identifier: Apache-2.0 */
#include "store.h"

#include <errno.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const schema_v1 =
	"CREATE TABLE IF NOT EXISTS nodes (node_id INTEGER PRIMARY KEY, state TEXT,"
	" last_seen_ns INTEGER, app_version TEXT, active_slot TEXT, sec_counter INTEGER);"
	"CREATE TABLE IF NOT EXISTS samples (ts_ns INTEGER, node_id INTEGER,"
	" signal_id INTEGER, value REAL);"
	"CREATE INDEX IF NOT EXISTS samples_ts ON samples(ts_ns);"
	"CREATE TABLE IF NOT EXISTS events (ts_ns INTEGER, node_id INTEGER, type TEXT,"
	" detail TEXT);"
	"CREATE TABLE IF NOT EXISTS updates (id INTEGER PRIMARY KEY, node_id INTEGER,"
	" image_sha256 TEXT, version TEXT, sec_counter INTEGER, started_ns INTEGER,"
	" finished_ns INTEGER, result TEXT, nrc INTEGER);";

static const char *const schema_v2 = "ALTER TABLE updates ADD COLUMN reason TEXT;";

static int exec(struct store *s, const char *sql)
{
	return sqlite3_exec(s->db, sql, NULL, NULL, NULL) == SQLITE_OK ? 0 : -EIO;
}

static int integrity_ok(sqlite3 *db)
{
	sqlite3_stmt *st;
	int ok = 0;

	if (sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &st, NULL) != SQLITE_OK)
		return 0;
	if (sqlite3_step(st) == SQLITE_ROW) {
		const unsigned char *r = sqlite3_column_text(st, 0);

		ok = r && strcmp((const char *)r, "ok") == 0;
	}
	sqlite3_finalize(st);
	return ok;
}

static int user_version(sqlite3 *db)
{
	sqlite3_stmt *st;
	int v = -1;

	if (sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &st, NULL) != SQLITE_OK)
		return -1;
	if (sqlite3_step(st) == SQLITE_ROW)
		v = sqlite3_column_int(st, 0);
	sqlite3_finalize(st);
	return v;
}

static int open_db(struct store *s)
{
	int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;

	if (sqlite3_open_v2(s->path, &s->db, flags, NULL) != SQLITE_OK) {
		sqlite3_close(s->db);
		s->db = NULL;
		return -EIO;
	}
	sqlite3_busy_timeout(s->db, 0); /* never block the loop */
	return 0;
}

int store_open(struct store *s, const char *path, uint32_t ring_cap, uint64_t max_rows,
	       uint64_t now_ns)
{
	int v;

	memset(s, 0, sizeof(*s));
	snprintf(s->path, sizeof(s->path), "%s", path);
	s->ring_cap = ring_cap ? ring_cap : 1;
	s->max_rows = max_rows;
	s->ring = calloc(s->ring_cap, sizeof(*s->ring));
	if (!s->ring)
		return -ENOMEM;
	if (open_db(s) < 0)
		return -EIO;

	/* A corrupt file is moved aside and a new one started (spec 6.9). */
	if (strcmp(path, ":memory:") != 0 && !integrity_ok(s->db)) {
		char aside[300];

		sqlite3_close(s->db);
		s->db = NULL;
		snprintf(aside, sizeof(aside), "%s.corrupt-%llu", s->path,
			 (unsigned long long)(now_ns / 1000000000u));
		if (rename(s->path, aside) < 0)
			return -errno;
		s->st.recovered_corrupt = true;
		if (open_db(s) < 0)
			return -EIO;
	}
	if (exec(s, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;") < 0)
		return -EIO;
	v = user_version(s->db);
	if (v > STORE_SCHEMA_VERSION)
		return -EPROTO; /* written by a newer gatewayd: refuse, keep data */
	/* migrations, one step per version; later versions add steps here */
	if (v < 1) { /* 0 (empty) to 1 */
		if (exec(s, "BEGIN;") < 0 || exec(s, schema_v1) < 0 ||
		    exec(s, "PRAGMA user_version = 1; COMMIT;") < 0)
			return -EIO;
	}
	if (v < 2) { /* 1 to 2: the reason for an update's result */
		if (exec(s, "BEGIN;") < 0 || exec(s, schema_v2) < 0 ||
		    exec(s, "PRAGMA user_version = 2; COMMIT;") < 0)
			return -EIO;
	}
	if (s->st.recovered_corrupt)
		(void)store_event(s, now_ns, 0, "store_recovered", "corrupt database moved aside");
	return 0;
}

void store_close(struct store *s)
{
	if (s->db)
		sqlite3_close(s->db);
	s->db = NULL;
	free(s->ring);
	s->ring = NULL;
}

void store_queue_sample(struct store *s, uint64_t ts_ns, uint8_t node, uint16_t signal_id,
			double value)
{
	struct store_sample *x = &s->ring[s->ring_head];

	x->ts_ns = ts_ns;
	x->node = node;
	x->signal_id = signal_id;
	x->value = value;
	s->ring_head = (s->ring_head + 1) % s->ring_cap;
	if (s->ring_len < s->ring_cap)
		s->ring_len++;
	else
		s->st.dropped++; /* overwrote the oldest */
	s->st.queued++;
}

int store_flush(struct store *s, uint64_t now_ns)
{
	sqlite3_stmt *st = NULL;
	uint32_t start = (s->ring_head + s->ring_cap - s->ring_len) % s->ring_cap;
	uint32_t n = s->ring_len;

	if (n == 0)
		return 0;
	s->st.flushes++;
	if (sqlite3_exec(s->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK)
		goto fail;
	if (sqlite3_prepare_v2(s->db,
			       "INSERT INTO samples(ts_ns,node_id,signal_id,value) VALUES(?,?,?,?)",
			       -1, &st, NULL) != SQLITE_OK)
		goto rollback;
	for (uint32_t i = 0; i < n; i++) {
		const struct store_sample *x = &s->ring[(start + i) % s->ring_cap];

		sqlite3_bind_int64(st, 1, (sqlite3_int64)x->ts_ns);
		sqlite3_bind_int(st, 2, x->node);
		sqlite3_bind_int(st, 3, x->signal_id);
		sqlite3_bind_double(st, 4, x->value);
		if (sqlite3_step(st) != SQLITE_DONE)
			goto rollback;
		sqlite3_reset(st);
	}
	sqlite3_finalize(st);
	if (sqlite3_exec(s->db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK)
		goto rollback;
	s->ring_len = 0;
	s->st.written += n;
	s->st.first_failure_ns = 0;
	return (int)n;
rollback:
	if (st)
		sqlite3_finalize(st);
	(void)sqlite3_exec(s->db, "ROLLBACK", NULL, NULL, NULL);
fail:
	s->st.failed_flushes++;
	if (s->st.first_failure_ns == 0)
		s->st.first_failure_ns = now_ns ? now_ns : 1;
	return -EIO;
}

int64_t store_count(struct store *s, const char *table)
{
	char sql[96];
	sqlite3_stmt *st;
	int64_t n = -1;

	snprintf(sql, sizeof(sql), "SELECT COUNT(*) FROM %s", table);
	if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK)
		return -1;
	if (sqlite3_step(st) == SQLITE_ROW)
		n = sqlite3_column_int64(st, 0);
	sqlite3_finalize(st);
	return n;
}

int store_retention(struct store *s)
{
	int64_t n = store_count(s, "samples");
	char sql[160];
	int changes;

	if (s->max_rows == 0 || n <= (int64_t)s->max_rows)
		return 0;
	snprintf(sql, sizeof(sql),
		 "DELETE FROM samples WHERE rowid IN (SELECT rowid FROM samples"
		 " ORDER BY ts_ns LIMIT %lld)",
		 (long long)(n - (int64_t)s->max_rows));
	if (exec(s, sql) < 0)
		return -EIO;
	changes = sqlite3_changes(s->db);
	s->st.deleted_by_retention += (uint64_t)changes;
	return changes;
}

int store_event(struct store *s, uint64_t ts_ns, uint8_t node, const char *type, const char *detail)
{
	sqlite3_stmt *st;
	int rc;

	if (sqlite3_prepare_v2(s->db, "INSERT INTO events VALUES(?,?,?,?)", -1, &st, NULL) !=
	    SQLITE_OK)
		return -EIO;
	sqlite3_bind_int64(st, 1, (sqlite3_int64)ts_ns);
	sqlite3_bind_int(st, 2, node);
	sqlite3_bind_text(st, 3, type, -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(st, 4, detail ? detail : "", -1, SQLITE_TRANSIENT);
	rc = sqlite3_step(st) == SQLITE_DONE ? 0 : -EIO;
	sqlite3_finalize(st);
	return rc;
}

int64_t store_update_begin(struct store *s, uint8_t node, const char *sha256_hex,
			   const char *version, uint32_t sec_counter, uint64_t ts_ns)
{
	sqlite3_stmt *st;
	int64_t id = -EIO;

	if (sqlite3_prepare_v2(s->db,
			       "INSERT INTO updates(node_id,image_sha256,version,sec_counter,"
			       "started_ns,result,nrc) VALUES(?,?,?,?,?,'running',0)",
			       -1, &st, NULL) != SQLITE_OK)
		return -EIO;
	sqlite3_bind_int(st, 1, node);
	sqlite3_bind_text(st, 2, sha256_hex, -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(st, 3, version, -1, SQLITE_TRANSIENT);
	sqlite3_bind_int64(st, 4, sec_counter);
	sqlite3_bind_int64(st, 5, (sqlite3_int64)ts_ns);
	if (sqlite3_step(st) == SQLITE_DONE)
		id = sqlite3_last_insert_rowid(s->db);
	sqlite3_finalize(st);
	return id;
}

int store_update_finish_reason(struct store *s, int64_t id, const char *result, int nrc,
			       const char *reason, uint64_t ts_ns)
{
	sqlite3_stmt *st;
	int rc;

	if (sqlite3_prepare_v2(
		    s->db, "UPDATE updates SET result=?, nrc=?, finished_ns=?, reason=? WHERE id=?",
		    -1, &st, NULL) != SQLITE_OK)
		return -EIO;
	sqlite3_bind_text(st, 1, result, -1, SQLITE_TRANSIENT);
	sqlite3_bind_int(st, 2, nrc);
	sqlite3_bind_int64(st, 3, (sqlite3_int64)ts_ns);
	if (reason)
		sqlite3_bind_text(st, 4, reason, -1, SQLITE_TRANSIENT);
	else
		sqlite3_bind_null(st, 4);
	sqlite3_bind_int64(st, 5, id);
	rc = sqlite3_step(st) == SQLITE_DONE ? 0 : -EIO;
	sqlite3_finalize(st);
	return rc;
}

int store_update_finish(struct store *s, int64_t id, const char *result, int nrc, uint64_t ts_ns)
{
	return store_update_finish_reason(s, id, result, nrc, NULL, ts_ns);
}

int64_t store_update_rejected(struct store *s, uint8_t node, const char *sha256_hex,
			      const char *version, uint32_t sec_counter, const char *reason,
			      uint64_t ts_ns)
{
	int64_t id = store_update_begin(s, node, sha256_hex, version, sec_counter, ts_ns);

	if (id < 0)
		return id;
	if (store_update_finish_reason(s, id, "rejected", 0, reason, ts_ns) < 0)
		return -EIO;
	return id;
}

int store_update_mark_interrupted(struct store *s, uint64_t ts_ns, uint32_t *node_mask)
{
	char sql[128];
	sqlite3_stmt *st;

	*node_mask = 0;
	if (sqlite3_prepare_v2(s->db, "SELECT node_id FROM updates WHERE result='running'", -1, &st,
			       NULL) != SQLITE_OK)
		return -EIO;
	while (sqlite3_step(st) == SQLITE_ROW) {
		int n = sqlite3_column_int(st, 0);

		if (n >= 0 && n < 32)
			*node_mask |= 1u << n;
	}
	sqlite3_finalize(st);

	snprintf(sql, sizeof(sql),
		 "UPDATE updates SET result='interrupted', finished_ns=%llu"
		 " WHERE result='running'",
		 (unsigned long long)ts_ns);
	if (exec(s, sql) < 0)
		return -EIO;
	return sqlite3_changes(s->db);
}

int store_node_upsert(struct store *s, uint8_t node, const char *state, uint64_t last_seen_ns,
		      const char *app_version, const char *active_slot, int64_t sec_counter)
{
	sqlite3_stmt *st;
	int rc;

	if (sqlite3_prepare_v2(
		    s->db,
		    "INSERT INTO nodes VALUES(?,?,?,?,?,?) ON CONFLICT(node_id) DO UPDATE"
		    " SET state=excluded.state, last_seen_ns=excluded.last_seen_ns,"
		    " app_version=COALESCE(excluded.app_version, app_version),"
		    " active_slot=COALESCE(excluded.active_slot, active_slot),"
		    " sec_counter=COALESCE(excluded.sec_counter, sec_counter)",
		    -1, &st, NULL) != SQLITE_OK)
		return -EIO;
	sqlite3_bind_int(st, 1, node);
	sqlite3_bind_text(st, 2, state, -1, SQLITE_TRANSIENT);
	sqlite3_bind_int64(st, 3, (sqlite3_int64)last_seen_ns);
	if (app_version)
		sqlite3_bind_text(st, 4, app_version, -1, SQLITE_TRANSIENT);
	else
		sqlite3_bind_null(st, 4);
	if (active_slot)
		sqlite3_bind_text(st, 5, active_slot, -1, SQLITE_TRANSIENT);
	else
		sqlite3_bind_null(st, 5);
	if (sec_counter >= 0)
		sqlite3_bind_int64(st, 6, sec_counter);
	else
		sqlite3_bind_null(st, 6);
	rc = sqlite3_step(st) == SQLITE_DONE ? 0 : -EIO;
	sqlite3_finalize(st);
	return rc;
}

bool store_unhealthy(const struct store *s, uint64_t now_ns, uint64_t limit_ns)
{
	return s->st.first_failure_ns != 0 && now_ns - s->st.first_failure_ns > limit_ns;
}
