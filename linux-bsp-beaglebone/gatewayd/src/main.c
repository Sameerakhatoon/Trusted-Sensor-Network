/* SPDX-License-Identifier: Apache-2.0 */
/*
 * gatewayd: the trusted sensor network gateway daemon.
 *
 * One process, one epoll loop (ADR-07): the CAN_RAW telemetry socket, one
 * ISO-TP socket per node under update, the IIO buffer and event fds, the
 * MQTT socket, timers, a signalfd and the control socket.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "can_port.h"
#include "config.h"
#include "ctl.h"
#include "gwlog.h"
#include "iio_reader.h"
#include "imgverify.h"
#include "json.h"
#include "loop.h"
#include "crashrec.h"
#include "nodes.h"
#include "quiet.h"
#include "store.h"
#include "updater.h"
#include "uds_client.h"
#include "uplink.h"

#ifndef GATEWAYD_VERSION
#define GATEWAYD_VERSION "dev"
#endif

#define MAX_UPDATES 2 /* GW-UDS-09: two nodes at once */
#define MAX_SIG 16
#define IMG_MAX (384u * 1024u)

struct last_values {
	bool valid;
	uint64_t ts_ns;
	double v[MAX_SIG];
};

struct upd_slot {
	struct updater u;
	struct isotp_port port;
	uint8_t *img[2];
	size_t len[2];
	int64_t row;
	bool in_use;
};

struct gw {
	struct gw_config cfg;
	struct loop loop;
	struct can_port can;
	struct can_health canh;
	struct nodes nodes;
	struct store store;
	bool store_ok;
	struct ctl ctl;
	struct iio_reader iio;
	bool iio_ok;
	struct uplink up;
	struct keyset keys;
	struct upd_slot upd[MAX_UPDATES];
	struct bus_quiet bq;
	struct crash_read {
		int state; /* 0 none, 1 reading, 2 done, 3 failed */
		uint8_t data[640];
		size_t n;
		char why[64];
	} crash[NODES_MAX + 1];
	struct last_values last[NODES_MAX + 1][16];
	uint8_t hb_counter;
	uint64_t ticks;
	int sfd;
};

static struct gw G;

static uint64_t wall_s(void)
{
	return (uint64_t)time(NULL);
}

static uint64_t wall_ns(void)
{
	struct timespec t;

	clock_gettime(CLOCK_REALTIME, &t);
	return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void publish_event(int node, const char *type, const char *detail)
{
	char p[UPLINK_MSG_MAX];

	if (G.store_ok)
		(void)store_event(&G.store, loop_clock_monotonic(), (uint8_t)node, type, detail);
	if (uplink_fmt_event(p, sizeof(p), wall_s(), node, type, detail) > 0)
		uplink_publish(&G.up, "events", p, 1);
}

/* ---- telemetry ---------------------------------------------------------- */

static void on_sample(void *ctx, uint8_t node, const struct can_msg_def *def, const double *v,
		      uint64_t ts_ns)
{
	size_t mi = (size_t)(def - can_msgs);

	(void)ctx;
	if (strcmp(def->name, NODES_HEARTBEAT_MSG) == 0 &&
	    bq_on_status(&G.bq, node, G.nodes.n[node].node_state))
		gwlog(GWLOG_NOTICE, node, "uds", "BUS_AWAKE",
		      "node %u is awake again; the bus is no longer quiet, heartbeat resumes",
		      node);
	for (size_t i = 0; i < def->n_signals; i++)
		if (G.store_ok)
			store_queue_sample(&G.store, ts_ns, node, def->signals[i].signal_id, v[i]);
	if (mi < 16 && def->n_signals <= MAX_SIG) {
		G.last[node][mi].valid = true;
		G.last[node][mi].ts_ns = ts_ns;
		memcpy(G.last[node][mi].v, v, def->n_signals * sizeof(double));
	}
}

static void on_liveness(void *ctx, uint8_t node, enum node_liveness from, enum node_liveness to)
{
	char d[64];

	(void)ctx;
	snprintf(d, sizeof(d), "%s -> %s", node_liveness_name(from), node_liveness_name(to));
	gwlog(to == NODE_ONLINE ? GWLOG_INFO : GWLOG_WARNING, node, "telemetry", "NODE_LIVENESS",
	      "node %u %s", node, d);
	publish_event(node, "liveness", d);
	if (G.store_ok)
		(void)store_node_upsert(&G.store, node, node_liveness_name(to),
					G.nodes.n[node].last_seen_ns, NULL, NULL, -1);
}

static void can_cb(void *ctx, uint32_t events)
{
	struct gw_frame f;
	uint64_t ts;
	int rc;

	(void)ctx;
	(void)events;
	/* bounded per wake-up so a flood cannot starve the other sources */
	for (int i = 0; i < 256 && (rc = G.can.ops->recv(&G.can, &f, &ts)) > 0; i++) {
		/* Liveness runs on monotonic time (nodes_tick) and samples are
		 * stored in wall time, so both clocks go to nodes_rx_at(). The
		 * sample time is CLOCK_REALTIME read here, the same clock as the
		 * gateway's own samples in tick_1s(); the store commits once a
		 * second, so a receive time read in user space is precise
		 * enough, and it does not depend on SO_TIMESTAMP arriving. */
		if (f.can_id & GW_CAN_ERR_FLAG) {
			enum can_ctrl_state before = G.canh.state;

			can_health_update(&G.canh, &f);
			if (G.canh.state != before) {
				gwlog(GWLOG_WARNING, 0, "can", "CAN_STATE", "%s -> %s",
				      can_ctrl_state_name(before),
				      can_ctrl_state_name(G.canh.state));
				publish_event(0, "can_state", can_ctrl_state_name(G.canh.state));
			}
			continue;
		}
		nodes_rx_at(&G.nodes, &f, loop_clock_monotonic(), wall_ns());
	}
}

static void send_heartbeat(void)
{
	struct gw_frame f;
	bool updating = false;

	for (int i = 0; i < MAX_UPDATES; i++)
		updating |= G.upd[i].in_use;
	memset(&f, 0, sizeof(f));
	f.can_id = 0x010; /* GW_HEARTBEAT */
	f.dlc = 8;
	insert_bits(f.data, 0, 32, SIG_INTEL, wall_s() & 0xFFFFFFFFu);
	insert_bits(f.data, 32, 8, SIG_INTEL, updating ? 2u : (G.store_ok ? 1u : 3u));
	e2e_seal(&f, 0, G.hb_counter++);
	(void)G.can.ops->send(&G.can, &f);
}

/* ---- spectral sensor ---------------------------------------------------- */

static void iio_cb(void *ctx, uint32_t events)
{
	uint8_t buf[1024];
	ssize_t n;

	(void)ctx;
	(void)events;
	while ((n = read(G.iio.fd, buf, sizeof(buf))) > 0)
		(void)iio_feed(&G.iio, buf, (size_t)n);
}

static void iio_event_cb(void *ctx, uint32_t events)
{
	uint8_t ev[16];
	bool rising;

	(void)ctx;
	(void)events;
	while (read(G.iio.event_fd, ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
		G.iio.events++;
		if (iio_event_is_threshold(ev, &rising) && rising) {
			G.iio.tamper_events++;
			gwlog(GWLOG_WARNING, 0, "iio", "TAMPER", "light inside the enclosure");
			publish_event(0, "tamper", "AS7341 clear channel above threshold");
		}
	}
}

static void iio_setup(void)
{
	int rc = iio_find(&G.iio, G.cfg.sysfs_root, G.cfg.dev_root, G.cfg.iio_name);

	if (rc == 0)
		rc = iio_load_layout(&G.iio);
	if (rc == 0)
		rc = iio_start(&G.iio, G.cfg.iio_trigger[0] ? G.cfg.iio_trigger : NULL);
	if (rc == 0 && loop_add_fd(&G.loop, G.iio.fd, EPOLLIN, iio_cb, NULL) == 0) {
		if (G.iio.event_fd >= 0)
			(void)loop_add_fd(&G.loop, G.iio.event_fd, EPOLLIN, iio_event_cb, NULL);
		G.iio_ok = true;
		gwlog(GWLOG_INFO, 0, "iio", "IIO_UP", "%s: %u channels, %u-byte scans",
		      G.iio.dev_node, G.iio.n_ch, G.iio.scan_bytes);
	} else {
		gwlog(GWLOG_WARNING, 0, "iio", "IIO_MISSING",
		      "no %s IIO device (%d); spectral logging disabled", G.cfg.iio_name, rc);
	}
}

/* ---- updates ------------------------------------------------------------ */

static void hex32(const uint8_t *d, char *out)
{
	for (int i = 0; i < 32; i++)
		snprintf(out + 2 * i, 3, "%02x", d[i]);
}

static void upd_fd_cb(void *ctx, uint32_t events)
{
	struct upd_slot *s = ctx;

	updater_on_event(&s->u, events);
}

static void upd_release(struct upd_slot *s)
{
	if (s->port.sock >= 0) {
		loop_del_fd(&G.loop, s->port.sock);
		s->port.ops->close(&s->port);
	}
	for (int i = 0; i < 2; i++) {
		free(s->img[i]);
		s->img[i] = NULL;
	}
	s->in_use = false;
}

static void upd_release_cb(void *ctx)
{
	upd_release(ctx);
}

/* The image's SHA-256 (hex) and version as stored in the updates table. */
static void upd_ids(const struct updater *u, char sha[65], char ver[32])
{
	hex32(u->sum.sha256, sha);
	snprintf(ver, 32, "%u.%u.%u", u->sum.version >> 24, (u->sum.version >> 16) & 0xFFu,
		 u->sum.version & 0xFFFFu);
}

static void upd_done(void *ctx, struct updater *u)
{
	struct upd_slot *s = ctx;
	char d[160];

	snprintf(d, sizeof(d), "%s: %s", upd_result_name(u->result), u->why);
	gwlog(u->result == UPD_RES_SUCCESS ? GWLOG_NOTICE : GWLOG_WARNING, u->node, "uds",
	      "UPDATE_RESULT", "node %u update %s (last NRC 0x%02X %s)", u->node, d, u->last_nrc,
	      uds_nrc_name(u->last_nrc));
	if (G.store_ok && s->row > 0) {
		(void)store_update_finish_reason(&G.store, s->row, upd_result_name(u->result),
						 u->last_nrc, u->why, loop_clock_monotonic());
	} else if (G.store_ok && u->result == UPD_RES_REJECTED) {
		/* stage 1 (GW-IMG-05): rejected inside updater_start(), before
		 * any traffic and before start_update() opens a row */
		char sha[65], ver[32];

		upd_ids(u, sha, ver);
		s->row = store_update_rejected(&G.store, u->node, sha, ver, u->sum.sec_counter,
					       u->why, loop_clock_monotonic());
	}
	publish_event(u->node, "update", d);
	G.nodes.n[u->node].updating = false;
	/* release from the loop, not from inside the updater's callback */
	(void)loop_timer_add(&G.loop, 0, 0, upd_release_cb, s);
}

static int load_file(const char *path, uint8_t **buf, size_t *len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	struct stat st;
	ssize_t n;

	if (fd < 0)
		return -errno;
	if (fstat(fd, &st) < 0 || st.st_size <= 0 || (size_t)st.st_size > IMG_MAX) {
		close(fd);
		return -EFBIG;
	}
	*buf = malloc((size_t)st.st_size);
	if (!*buf) {
		close(fd);
		return -ENOMEM;
	}
	n = read(fd, *buf, (size_t)st.st_size);
	close(fd);
	if (n != st.st_size) {
		free(*buf);
		*buf = NULL;
		return -EIO;
	}
	*len = (size_t)n;
	return 0;
}

/* NODE_STATUS of the trial image: it booted as a trial and has asked to be
 * confirmed (CAN contract signals trial_boot and confirmed). */
static bool node_confirm_requested(void *ctx, uint8_t node, uint32_t since)
{
	(void)ctx;
	return node >= 1 && node <= NODES_MAX && G.nodes.n[node].status_count != since &&
	       G.nodes.n[node].trial_boot && G.nodes.n[node].confirmed;
}

static uint32_t node_status_mark(void *ctx, uint8_t node)
{
	(void)ctx;
	return node >= 1 && node <= NODES_MAX ? G.nodes.n[node].status_count : 0;
}

static int start_update(uint8_t node, char (*paths)[256], int n, char *err, size_t errcap)
{
	struct upd_slot *s = NULL;
	const uint8_t *imgs[2];
	int rc;

	if (node < can_node_min || node > can_node_max || n < 1 || n > 2) {
		snprintf(err, errcap, "bad node or image count");
		return -EINVAL;
	}
	for (int i = 0; i < MAX_UPDATES; i++) {
		if (G.upd[i].in_use && G.upd[i].u.node == node) {
			snprintf(err, errcap, "node %u is already updating", node);
			return -EBUSY;
		}
		if (!G.upd[i].in_use && !s)
			s = &G.upd[i];
	}
	if (!s) {
		snprintf(err, errcap, "two updates already running");
		return -EBUSY;
	}
	memset(s, 0, sizeof(*s));
	s->port.sock = -1;
	for (int i = 0; i < n; i++) {
		rc = load_file(paths[i], &s->img[i], &s->len[i]);
		if (rc < 0) {
			snprintf(err, errcap, "cannot read %.96s: %s", paths[i], strerror(-rc));
			upd_release(s);
			return rc;
		}
		imgs[i] = s->img[i];
	}
	s->port.ops = &isotp_port_socket_ops;
	rc = s->port.ops->open(&s->port, G.cfg.can_if, isotp_req_id(node), isotp_resp_id(node),
			       can_uds.isotp_padding);
	if (rc < 0 || loop_add_fd(&G.loop, s->port.sock, EPOLLIN, upd_fd_cb, s) < 0) {
		snprintf(err, errcap, "ISO-TP socket: %s", strerror(rc < 0 ? -rc : EIO));
		upd_release(s);
		return -EIO;
	}
	s->in_use = true;
	G.nodes.n[node].updating = true;
	rc = updater_start(&s->u, node, &G.loop, &s->port, &G.keys, imgs, s->len, (unsigned int)n,
			   G.cfg.confirm_timeout_s, upd_done, s);
	s->u.confirm_requested = node_confirm_requested;
	s->u.status_mark = node_status_mark;
	if (rc < 0) {
		snprintf(err, errcap, "updater: %s", strerror(-rc));
		upd_release(s);
		return rc;
	}
	if (s->u.state == UPD_REJECTED)
		return 0; /* upd_done already ran and stored the row; nothing was sent */
	{
		char sha[65], ver[32];

		upd_ids(&s->u, sha, ver);
		if (G.store_ok)
			s->row = store_update_begin(&G.store, node, sha, ver, s->u.sum.sec_counter,
						    loop_clock_monotonic());
	}
	gwlog(GWLOG_NOTICE, node, "uds", "UPDATE_START", "node %u update started", node);
	return 0;
}

/* After a crash or power cut mid-update: mark the row and reset the node
 * so it boots its last good slot (spec 6.10). */
struct reset_job {
	struct isotp_port port;
	struct uds_client uds;
	bool done;
};

static void reset_done(void *ctx, enum uds_status st, const uint8_t *r, size_t n)
{
	struct reset_job *j = ctx;

	(void)st;
	(void)r;
	(void)n;
	loop_del_fd(&G.loop, j->port.sock);
	j->port.ops->close(&j->port);
	j->done = true; /* freed by reset_fd_cb, after uds_on_event() returns */
}

static void reset_fd_cb(void *ctx, uint32_t ev)
{
	struct reset_job *j = ctx;

	uds_on_event(&j->uds, ev);
	if (j->done)
		free(j);
}

static void reset_node(uint8_t node)
{
	static const uint8_t req[2] = {0x11, 0x01};
	struct reset_job *j = calloc(1, sizeof(*j));

	if (!j)
		return;
	j->port.ops = &isotp_port_socket_ops;
	if (j->port.ops->open(&j->port, G.cfg.can_if, isotp_req_id(node), isotp_resp_id(node),
			      can_uds.isotp_padding) < 0) {
		free(j);
		return;
	}
	uds_init(&j->uds, &j->port, &G.loop);
	if (loop_add_fd(&G.loop, j->port.sock, EPOLLIN, reset_fd_cb, j) < 0 ||
	    uds_request(&j->uds, req, sizeof(req), reset_done, j) < 0) {
		j->port.ops->close(&j->port);
		free(j);
	}
}

/* Quiet mode, one job per node: 10 03 (extended session), then
 * 31 01 FF02 <timeout s, u16 BE> (repo 3). */
struct quiet_job {
	struct isotp_port port;
	struct uds_client uds;
	uint8_t node;
	int step;
	uint16_t timeout_s;
	bool done;
};

static void quiet_step(struct quiet_job *j);

/* Close now, free later: this runs inside uds_on_event(), which still uses
 * the client after the callback returns; quiet_fd_cb() frees the job. */
static void quiet_finish(struct quiet_job *j)
{
	loop_del_fd(&G.loop, j->port.sock);
	j->port.ops->close(&j->port);
	j->done = true;
}

static void quiet_done(void *ctx, enum uds_status st, const uint8_t *r, size_t n)
{
	struct quiet_job *j = ctx;

	if (st != UDS_OK) {
		gwlog(GWLOG_WARNING, j->node, "uds", "QUIET_REFUSED",
		      "node %u did not accept quiet mode at step %d (%s, NRC 0x%02X)", j->node,
		      j->step, st == UDS_NEGATIVE ? "negative" : "no response",
		      st == UDS_NEGATIVE && n >= 3 ? r[2] : 0);
		quiet_finish(j);
		return;
	}
	if (++j->step < 2) {
		quiet_step(j);
		return;
	}
	gwlog(GWLOG_INFO, j->node, "uds", "QUIET_START", "node %u accepted quiet mode", j->node);
	quiet_finish(j);
}

static void quiet_fd_cb(void *ctx, uint32_t ev)
{
	struct quiet_job *j = ctx;

	uds_on_event(&j->uds, ev);
	if (j->done)
		free(j);
}

static void quiet_step(struct quiet_job *j)
{
	uint8_t req[6];
	size_t n;

	if (j->step == 0) {
		req[0] = 0x10;
		req[1] = 0x03;
		n = 2;
	} else {
		req[0] = 0x31;
		req[1] = 0x01;
		req[2] = 0xFF;
		req[3] = 0x02;
		req[4] = (uint8_t)(j->timeout_s >> 8);
		req[5] = (uint8_t)j->timeout_s;
		n = 6;
	}
	if (uds_request(&j->uds, req, n, quiet_done, j) < 0)
		quiet_finish(j);
}

static int quiet_node(uint8_t node, uint16_t timeout_s)
{
	struct quiet_job *j = calloc(1, sizeof(*j));

	if (!j)
		return -1;
	j->node = node;
	j->timeout_s = timeout_s;
	j->port.ops = &isotp_port_socket_ops;
	if (j->port.ops->open(&j->port, G.cfg.can_if, isotp_req_id(node), isotp_resp_id(node),
			      can_uds.isotp_padding) < 0) {
		free(j);
		return -1;
	}
	uds_init(&j->uds, &j->port, &G.loop);
	if (loop_add_fd(&G.loop, j->port.sock, EPOLLIN, quiet_fd_cb, j) < 0) {
		j->port.ops->close(&j->port);
		free(j);
		return -1;
	}
	quiet_step(j);
	if (j->done) { /* the first request could not be sent */
		free(j);
		return -1;
	}
	return 0;
}

/* gwctl crash: read DID 0xFD23 once (the node marks its record as read) */
struct crash_job {
	struct isotp_port port;
	struct uds_client uds;
	uint8_t node;
	bool done;
};

static void crash_job_close(struct crash_job *j)
{
	loop_del_fd(&G.loop, j->port.sock);
	j->port.ops->close(&j->port);
	j->done = true; /* freed after uds_on_event() returns */
}

static void crash_done(void *ctx, enum uds_status st, const uint8_t *r, size_t n)
{
	struct crash_job *j = ctx;
	struct crash_read *c = &G.crash[j->node];

	if (st == UDS_OK && n >= 3 && n - 3 <= sizeof(c->data)) {
		memcpy(c->data, &r[3], n - 3);
		c->n = n - 3;
		c->state = 2;
	} else {
		snprintf(c->why, sizeof(c->why), "%s",
			 st == UDS_NEGATIVE ? "negative response"
			 : st == UDS_OK	    ? "reply too long"
					    : "no response");
		c->state = 3;
	}
	crash_job_close(j);
}

static void crash_fd_cb(void *ctx, uint32_t ev)
{
	struct crash_job *j = ctx;

	uds_on_event(&j->uds, ev);
	if (j->done)
		free(j);
}

static int crash_start(uint8_t node)
{
	static const uint8_t req[3] = {0x22, 0xFD, 0x23};
	struct crash_job *j;

	for (int i = 0; i < MAX_UPDATES; i++)
		if (G.upd[i].in_use && G.upd[i].u.node == node)
			return -EBUSY;
	if (G.bq.quiet)
		return -EAGAIN;
	j = calloc(1, sizeof(*j));
	if (!j)
		return -ENOMEM;
	j->node = node;
	j->port.ops = &isotp_port_socket_ops;
	if (j->port.ops->open(&j->port, G.cfg.can_if, isotp_req_id(node), isotp_resp_id(node),
			      can_uds.isotp_padding) < 0) {
		free(j);
		return -EIO;
	}
	uds_init(&j->uds, &j->port, &G.loop);
	if (loop_add_fd(&G.loop, j->port.sock, EPOLLIN, crash_fd_cb, j) < 0) {
		j->port.ops->close(&j->port);
		free(j);
		return -EIO;
	}
	G.crash[node].state = 1;
	G.crash[node].n = 0;
	if (uds_request(&j->uds, req, sizeof(req), crash_done, j) < 0) {
		crash_job_close(j);
		free(j);
		G.crash[node].state = 3;
		return -EIO;
	}
	return 0;
}

static void cmd_crash(struct jbuf *b, long node, bool start)
{
	struct crash_read *c;
	struct crash_record rec;

	if (node < 1 || node > NODES_MAX) {
		jb_raw(b, "{\"ok\":false,\"error\":\"bad node\"}");
		return;
	}
	c = &G.crash[node];
	if (start) {
		int rc = crash_start((uint8_t)node);

		if (rc < 0) {
			jb_printf(b, "{\"ok\":false,\"error\":\"%s\"}",
				  rc == -EBUSY	  ? "an update is running on this node"
				  : rc == -EAGAIN ? "the bus is quiet"
						  : "could not start the read");
			return;
		}
	}
	switch (c->state) {
	case 1: jb_printf(b, "{\"ok\":true,\"node\":%ld,\"state\":\"reading\"}", node); return;
	case 3:
		jb_printf(b, "{\"ok\":true,\"node\":%ld,\"state\":\"failed\",\"why\":", node);
		jb_str(b, c->why);
		jb_raw(b, "}");
		return;
	case 2: break;
	default: jb_printf(b, "{\"ok\":true,\"node\":%ld,\"state\":\"none\"}", node); return;
	}
	if (crashrec_parse(c->data, c->n, &rec) < 0) {
		jb_printf(b,
			  "{\"ok\":true,\"node\":%ld,\"state\":\"done\",\"error\":"
			  "\"unknown or truncated 0xFD23 layout\",\"bytes\":%zu}",
			  node, c->n);
		return;
	}
	jb_printf(b, "{\"ok\":true,\"node\":%ld,\"state\":\"done\",\"record\":", node);
	crashrec_json(b, &rec);
	jb_raw(b, "}");
}

/* gwctl quiet: the whole bus (see quiet.h) */
static void cmd_quiet(struct jbuf *b, long timeout_s)
{
	unsigned int sent = 0;

	for (int i = 0; i < MAX_UPDATES; i++)
		if (G.upd[i].in_use) {
			jb_raw(b, "{\"ok\":false,\"error\":\"an update is running\"}");
			return;
		}
	if (timeout_s < 0 || timeout_s > 0xFFFF) {
		jb_raw(b, "{\"ok\":false,\"error\":\"timeout out of range (0 to 65535 s)\"}");
		return;
	}
	bq_enter(&G.bq, (uint16_t)timeout_s, loop_clock_monotonic());
	jb_raw(b, "{\"ok\":true,\"quiet\":true,\"nodes\":[");
	for (uint8_t n = 1; n <= NODES_MAX; n++) {
		if (G.nodes.n[n].live != NODE_ONLINE)
			continue;
		if (quiet_node(n, (uint16_t)timeout_s) == 0)
			jb_printf(b, "%s%u", sent++ ? "," : "", n);
	}
	jb_printf(b, "],\"timeout_s\":%ld}", timeout_s);
	gwlog(GWLOG_NOTICE, 0, "uds", "BUS_QUIET",
	      "bus quiet: 0xFF02 sent to %u node(s), timeout %ld s; the heartbeat is paused", sent,
	      timeout_s);
}

/* gwctl wake: the heartbeat resumes; its first frame is the wake edge */
static void cmd_wake(struct jbuf *b)
{
	bool was = G.bq.quiet;

	bq_wake(&G.bq);
	if (was && G.cfg.send_heartbeat)
		send_heartbeat();
	jb_printf(b, "{\"ok\":true,\"quiet\":false,\"was_quiet\":%s}", was ? "true" : "false");
	if (was)
		gwlog(GWLOG_NOTICE, 0, "uds", "BUS_AWAKE",
		      "bus woken by the operator; heartbeat resumes");
}

static void recover_interrupted(void)
{
	uint32_t mask = 0;
	int n;

	if (!G.store_ok)
		return;
	n = store_update_mark_interrupted(&G.store, loop_clock_monotonic(), &mask);
	if (n <= 0)
		return;
	for (uint8_t i = can_node_min; i <= can_node_max; i++) {
		if (!(mask & (1u << i)))
			continue;
		gwlog(GWLOG_WARNING, i, "uds", "UPDATE_INTERRUPTED",
		      "update of node %u was interrupted by a gateway restart; resetting it", i);
		publish_event(i, "update", "interrupted by gateway restart");
		reset_node(i);
	}
}

/* ---- control socket ----------------------------------------------------- */

static void cmd_status(struct jbuf *b)
{
	jb_printf(b,
		  "{\"ok\":true,\"version\":\"%s\",\"can\":{\"state\":\"%s\","
		  "\"err_frames\":%u,\"rx_overflows\":%u,\"bus_off\":%u,\"rx\":%llu},",
		  GATEWAYD_VERSION, can_ctrl_state_name(G.canh.state), G.canh.err_frames,
		  G.canh.rx_overflows, G.canh.bus_off_events, (unsigned long long)G.can.rx_frames);
	jb_printf(b,
		  "\"store\":{\"ok\":%s,\"queued\":%llu,\"written\":%llu,\"dropped\":%llu,"
		  "\"failed_flushes\":%llu,\"unhealthy\":%s},",
		  G.store_ok ? "true" : "false", (unsigned long long)G.store.st.queued,
		  (unsigned long long)G.store.st.written, (unsigned long long)G.store.st.dropped,
		  (unsigned long long)G.store.st.failed_flushes,
		  store_unhealthy(&G.store, loop_clock_monotonic(),
				  (uint64_t)G.cfg.store_unwritable_s * 1000000000ull)
			  ? "true"
			  : "false");
	jb_printf(b, "\"iio\":{\"ok\":%s,\"scans\":%llu,\"tamper\":%llu},",
		  G.iio_ok ? "true" : "false", (unsigned long long)G.iio.scans,
		  (unsigned long long)G.iio.tamper_events);
	jb_printf(b, "\"mqtt\":\"%s\",",
		  !G.cfg.uplink.enabled ? "disabled" : (G.up.connected ? "connected" : "down"));
	if (G.cfg.uplink.enabled && G.cfg.uplink.cert[0])
		jb_printf(b, "\"cert_days_left\":%ld,", uplink_cert_days_left(G.cfg.uplink.cert));
	jb_raw(b, "\"loop_hist_ms\":{");
	{
		static const char *const edges[LOOP_HIST_BUCKETS] = {"<0.1", "<1",  "<2",  "<5",
								     "<10",  "<20", "<50", ">=50"};
		for (int i = 0; i < LOOP_HIST_BUCKETS; i++)
			jb_printf(b, "%s\"%s\":%llu", i ? "," : "", edges[i],
				  (unsigned long long)G.loop.stats.hist[i]);
	}
	jb_printf(b, "},\"loop_max_us\":%llu,", (unsigned long long)(G.loop.stats.max_ns / 1000u));
	jb_printf(b, "\"bus\":{\"quiet\":%s,\"timeout_s\":%u,\"wakes\":%u},\"nodes\":[",
		  G.bq.quiet ? "true" : "false", G.bq.timeout_s, G.bq.wakes);
	for (uint8_t i = 1, first = 1; i <= NODES_MAX; i++) {
		const struct node_info *ni = &G.nodes.n[i];

		if (ni->live == NODE_UNSEEN)
			continue;
		jb_printf(b,
			  "%s{\"node\":%u,\"live\":\"%s\",\"frames\":%llu,\"bad_crc\":%u,"
			  "\"skipped\":%u,\"dlc_errors\":%u,\"slot\":\"%c\",\"updating\":%s}",
			  first ? "" : ",", i, node_liveness_name(ni->live),
			  (unsigned long long)ni->frames, ni->e2e_bad_crc, ni->e2e_skipped,
			  ni->dlc_errors, ni->active_slot ? 'B' : 'A',
			  ni->updating ? "true" : "false");
		first = 0;
	}
	jb_raw(b, "]}");
}

static void cmd_telemetry(struct jbuf *b, long node)
{
	if (node < 1 || node > NODES_MAX) {
		jb_raw(b, "{\"ok\":false,\"error\":\"bad node\"}");
		return;
	}
	jb_printf(b, "{\"ok\":true,\"node\":%ld,\"messages\":{", node);
	for (size_t m = 0, first = 1; m < can_n_msgs && m < 16; m++) {
		const struct last_values *lv = &G.last[node][m];

		if (!lv->valid)
			continue;
		jb_printf(b, "%s\"%s\":{", first ? "" : ",", can_msgs[m].name);
		for (size_t i = 0; i < can_msgs[m].n_signals; i++) {
			jb_printf(b, "%s\"%s\":", i ? "," : "", can_msgs[m].signals[i].name);
			jb_num(b, lv->v[i]); /* null when "not available" */
		}
		jb_raw(b, "}");
		first = 0;
	}
	jb_raw(b, "}}");
}

static void cmd_progress(struct jbuf *b, long node)
{
	for (int i = 0; i < MAX_UPDATES; i++) {
		const struct updater *u = &G.upd[i].u;

		if (u->node == node && (G.upd[i].in_use || u->result != UPD_RES_NONE)) {
			jb_printf(b,
				  "{\"ok\":true,\"node\":%ld,\"state\":\"%s\",\"result\":\"%s\","
				  "\"blocks_sent\":%u,\"blocks_total\":%u,\"why\":",
				  node, upd_state_name(u->state), upd_result_name(u->result),
				  u->blocks_sent, u->blocks_total);
			jb_str(b, u->why);
			jb_raw(b, "}");
			return;
		}
	}
	jb_printf(b, "{\"ok\":true,\"node\":%ld,\"state\":\"IDLE\"}", node);
}

static void ctl_handle(void *ctx, const char *js, char *out, size_t cap)
{
	struct jbuf b;
	char cmd[32];
	long node = 0;

	(void)ctx;
	jb_init(&b, out, cap);
	if (json_get_str(js, "cmd", cmd, sizeof(cmd)) < 0) {
		jb_raw(&b, "{\"ok\":false,\"error\":\"no cmd\"}");
		return;
	}
	(void)json_get_int(js, "node", &node);
	if (strcmp(cmd, "status") == 0 || strcmp(cmd, "health") == 0) {
		cmd_status(&b);
	} else if (strcmp(cmd, "telemetry") == 0) {
		cmd_telemetry(&b, node);
	} else if (strcmp(cmd, "update") == 0) {
		static char paths[2][256];
		char err[160] = "";
		int n = json_get_str_array(js, "images", paths, 2);

		if (n <= 0 || start_update((uint8_t)node, paths, n, err, sizeof(err)) < 0) {
			jb_raw(&b, "{\"ok\":false,\"error\":");
			jb_str(&b, err[0] ? err : "images missing");
			jb_raw(&b, "}");
		} else {
			cmd_progress(&b, node);
		}
	} else if (strcmp(cmd, "progress") == 0) {
		cmd_progress(&b, node);
	} else if (strcmp(cmd, "quiet") == 0) {
		long t = 0;

		(void)json_get_int(js, "timeout", &t);
		cmd_quiet(&b, t);
	} else if (strcmp(cmd, "wake") == 0) {
		cmd_wake(&b);
	} else if (strcmp(cmd, "crash") == 0) {
		long start = 0;

		(void)json_get_int(js, "start", &start);
		cmd_crash(&b, node, start != 0);
	} else if (strcmp(cmd, "abort") == 0) {
		for (int i = 0; i < MAX_UPDATES; i++)
			if (G.upd[i].in_use && G.upd[i].u.node == node)
				updater_abort(&G.upd[i].u, "aborted by operator");
		cmd_progress(&b, node);
	} else {
		jb_raw(&b, "{\"ok\":false,\"error\":\"unknown cmd\"}");
	}
	if (b.overflow)
		snprintf(out, cap, "{\"ok\":false,\"error\":\"reply too long\"}");
}

/* ---- periodic work ------------------------------------------------------ */

static void tick_1s(void *ctx)
{
	uint64_t now = loop_clock_monotonic();

	(void)ctx;
	G.ticks++;
	nodes_tick(&G.nodes, now);
	if (G.cfg.send_heartbeat && bq_may_transmit(&G.bq))
		send_heartbeat(); /* paused while the bus is quiet */
	if (G.store_ok) {
		/* samples.ts_ns is wall time for every row, the gateway's own
		 * (node 0) as well as the nodes' (can_cb): with monotonic time
		 * here the column mixed two clocks, and retention, which deletes
		 * by ts_ns, would have kept the wrong rows */
		uint64_t wall = wall_ns();

		if (G.iio_ok && G.iio.have_scan) {
			/* node 0 is the gateway; signal ids 1..n are the scan
			 * elements in index order */
			for (unsigned int i = 0; i < G.iio.n_ch; i++)
				if (strcmp(G.iio.ch[i].name, "in_timestamp") != 0)
					store_queue_sample(&G.store, wall, 0, (uint16_t)(i + 1),
							   G.iio.latest[i]);
			G.iio.have_scan = false;
		}
		store_queue_sample(&G.store, wall, 0, 100, (double)G.canh.state);
		store_queue_sample(&G.store, wall, 0, 101, (double)G.canh.rx_overflows);
		(void)store_flush(&G.store, now); /* one transaction per second */
		if (G.ticks % 60 == 0)
			(void)store_retention(&G.store);
	}
}

static void tick_mqtt(void *ctx)
{
	(void)ctx;
	for (uint8_t node = 1; node <= NODES_MAX; node++) {
		for (size_t m = 0; m < can_n_msgs && m < 16; m++) {
			const struct last_values *lv = &G.last[node][m];
			const char *names[MAX_SIG];
			char p[UPLINK_MSG_MAX];

			if (!lv->valid || !can_msgs[m].from_node)
				continue;
			for (size_t i = 0; i < can_msgs[m].n_signals; i++)
				names[i] = can_msgs[m].signals[i].name;
			if (uplink_fmt_telemetry(p, sizeof(p), node, wall_s(), names, lv->v,
						 can_msgs[m].n_signals) > 0) {
				char topic[48];

				snprintf(topic, sizeof(topic), "node/%u/telemetry", node);
				uplink_publish(&G.up, topic, p, 0);
			}
		}
	}
}

static void tick_watchdog(void *ctx)
{
	(void)ctx;
	(void)gw_sd_notify("WATCHDOG=1");
}

static void signal_cb(void *ctx, uint32_t events)
{
	struct signalfd_siginfo si;

	(void)ctx;
	(void)events;
	while (read(G.sfd, &si, sizeof(si)) == (ssize_t)sizeof(si)) {
		if (si.ssi_signo == SIGTERM || si.ssi_signo == SIGINT) {
			gwlog(GWLOG_NOTICE, 0, "core", "STOP", "signal %u, stopping", si.ssi_signo);
			loop_stop(&G.loop);
		}
	}
}

static void uplink_try(void *ctx);

static void uplink_try(void *ctx)
{
	(void)ctx;
	/* certificates need a correct clock and the BBB has no RTC battery */
	if (access("/run/systemd/timesync/synchronized", F_OK) != 0 &&
	    getenv("GATEWAYD_SKIP_TIMESYNC") == NULL) {
		(void)loop_timer_add(&G.loop, 5000000000ull, 0, uplink_try, NULL);
		return;
	}
	snprintf(G.cfg.uplink.version, sizeof(G.cfg.uplink.version), "%s", GATEWAYD_VERSION);
	if (uplink_start(&G.up, &G.loop, &G.cfg.uplink) < 0)
		gwlog(GWLOG_ERR, 0, "uplink", "UPLINK_CONFIG", "MQTT uplink could not start");
}

int main(int argc, char **argv)
{
	const char *conf = "/etc/gatewayd/gatewayd.conf";
	sigset_t mask;
	int rc, opt;

	while ((opt = getopt(argc, argv, "c:V")) != -1) {
		if (opt == 'c') {
			conf = optarg;
		} else if (opt == 'V') {
			printf("gatewayd %s (CAN contract %u)\n", GATEWAYD_VERSION,
			       can_contract_version);
			return 0;
		} else {
			fprintf(stderr, "usage: gatewayd [-c config] [-V]\n");
			return 2;
		}
	}
	gwlog_init("gatewayd", loop_clock_monotonic);
	config_defaults(&G.cfg);
	rc = config_load(&G.cfg, conf);
	if (rc > 0 || (rc < 0 && rc != -ENOENT)) {
		gwlog(GWLOG_ERR, 0, "core", "CONFIG", "%s: error at line %d", conf, rc);
		return 1;
	}
	uds_set_p2_floor(G.cfg.uds_p2_min_ms);
	if (loop_init(&G.loop, NULL) < 0)
		return 1;

	sigemptyset(&mask);
	sigaddset(&mask, SIGTERM);
	sigaddset(&mask, SIGINT);
	sigaddset(&mask, SIGHUP);
	sigprocmask(SIG_BLOCK, &mask, NULL);
	signal(SIGPIPE, SIG_IGN);
	G.sfd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
	(void)loop_add_fd(&G.loop, G.sfd, EPOLLIN, signal_cb, NULL);

	/* store */
	rc = store_open(&G.store, G.cfg.db_path, G.cfg.ring_samples, G.cfg.max_rows,
			loop_clock_monotonic());
	G.store_ok = rc == 0;
	if (!G.store_ok)
		gwlog(GWLOG_ERR, 0, "store", "STORE_OPEN", "%s: %s", G.cfg.db_path, strerror(-rc));
	else if (G.store.st.recovered_corrupt)
		gwlog(GWLOG_WARNING, 0, "store", "STORE_RECOVERED", "corrupt database moved aside");

	/* node keys */
	G.keys.board_rev = G.cfg.node_board_rev;
	G.keys.flash_kb = G.cfg.node_flash_kb;
	G.keys.production = G.cfg.production_keys;
	if (keyset_load(&G.keys, G.cfg.node_keys) < 0)
		gwlog(GWLOG_WARNING, 0, "uds", "NO_NODE_KEYS",
		      "no node root keys in %s: every image will be rejected", G.cfg.node_keys);

	/* CAN */
	if (nodes_init(&G.nodes, on_liveness, on_sample, NULL) < 0)
		return 1;
	G.can.ops = &can_port_socketcan_ops;
	G.can.sock = -1;
	G.canh.state = CAN_CTRL_ERROR_ACTIVE;
	rc = G.can.ops->open(&G.can, G.cfg.can_if);
	if (rc < 0) {
		gwlog(GWLOG_ERR, 0, "can", "CAN_OPEN", "%s: %s", G.cfg.can_if, strerror(-rc));
		return 1; /* systemd restarts us; health check fails meanwhile */
	}
	(void)loop_add_fd(&G.loop, G.can.sock, EPOLLIN, can_cb, NULL);

	iio_setup();

	if (ctl_open(&G.ctl, &G.loop, G.cfg.ctl_path, G.cfg.admin_group, ctl_handle, NULL) < 0)
		gwlog(GWLOG_ERR, 0, "ctl", "CTL_OPEN", "control socket %s failed", G.cfg.ctl_path);

	(void)loop_timer_add(&G.loop, 1000000000ull, 1000000000ull, tick_1s, NULL);
	(void)loop_timer_add(&G.loop, (uint64_t)UPLINK_TELEMETRY_PERIOD_S * 1000000000ull,
			     (uint64_t)UPLINK_TELEMETRY_PERIOD_S * 1000000000ull, tick_mqtt, NULL);
	if (gw_sd_watchdog_usec() > 0)
		(void)loop_timer_add(&G.loop, 0, gw_sd_watchdog_usec() * 500u, tick_watchdog, NULL);
	if (G.cfg.uplink.enabled)
		uplink_try(NULL);

	recover_interrupted();

	/* GW-SYS-01: ready only after CAN, store and IIO reader are set up */
	(void)gw_sd_notify("READY=1\nSTATUS=running");
	gwlog(GWLOG_NOTICE, 0, "core", "READY", "gatewayd %s ready on %s (store %s, iio %s)",
	      GATEWAYD_VERSION, G.cfg.can_if, G.store_ok ? "ok" : "unavailable",
	      G.iio_ok ? "ok" : "missing");

	rc = loop_run(&G.loop);

	(void)gw_sd_notify("STOPPING=1");
	for (int i = 0; i < MAX_UPDATES; i++)
		if (G.upd[i].in_use)
			updater_abort(&G.upd[i].u, "gatewayd stopping");
	if (G.store_ok)
		(void)store_flush(&G.store, loop_clock_monotonic());
	uplink_stop(&G.up);
	ctl_close(&G.ctl, G.cfg.ctl_path);
	iio_stop(&G.iio);
	G.can.ops->close(&G.can);
	store_close(&G.store);
	nodes_free(&G.nodes);
	loop_close(&G.loop);
	return rc < 0 ? 1 : 0;
}
