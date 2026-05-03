/* SPDX-License-Identifier: Apache-2.0 */
#include "uplink.h"

#include <errno.h>
#include <math.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <time.h>

#include "gwlog.h"
#include "json.h"

#ifdef GATEWAYD_WITH_MQTT
#include <mosquitto.h>
#endif

void uq_init(struct uplink_queue *q)
{
	memset(q, 0, sizeof(*q));
}

void uq_push(struct uplink_queue *q, const char *topic, const char *payload, int qos)
{
	struct uplink_msg *m;

	if (q->len == UPLINK_QUEUE) {
		q->head = (q->head + 1) % UPLINK_QUEUE;
		q->len--;
		q->dropped++;
	}
	m = &q->m[(q->head + q->len) % UPLINK_QUEUE];
	snprintf(m->topic, sizeof(m->topic), "%s", topic);
	snprintf(m->payload, sizeof(m->payload), "%s", payload);
	m->qos = qos;
	q->len++;
}

const struct uplink_msg *uq_peek(const struct uplink_queue *q)
{
	return q->len ? &q->m[q->head] : NULL;
}

void uq_pop(struct uplink_queue *q)
{
	if (q->len) {
		q->head = (q->head + 1) % UPLINK_QUEUE;
		q->len--;
	}
}

int uplink_fmt_telemetry(char *out, size_t cap, uint8_t node, uint64_t ts_s,
			 const char *const names[], const double values[], size_t n)
{
	struct jbuf b;

	jb_init(&b, out, cap);
	jb_printf(&b, "{\"node\":%u,\"ts\":%llu,\"v\":{", node, (unsigned long long)ts_s);
	for (size_t i = 0; i < n; i++) {
		if (i)
			jb_raw(&b, ",");
		jb_str(&b, names[i]);
		if (isfinite(values[i]))
			jb_printf(&b, ":%.6g", values[i]);
		else
			jb_raw(&b, ":null");
	}
	jb_raw(&b, "}}");
	return b.overflow ? -1 : (int)b.len;
}

int uplink_fmt_event(char *out, size_t cap, uint64_t ts_s, int node, const char *type,
		     const char *detail)
{
	struct jbuf b;

	jb_init(&b, out, cap);
	jb_printf(&b, "{\"ts\":%llu,\"node\":%d,\"type\":", (unsigned long long)ts_s, node);
	jb_str(&b, type);
	jb_raw(&b, ",\"detail\":");
	jb_str(&b, detail ? detail : "");
	jb_raw(&b, "}");
	return b.overflow ? -1 : (int)b.len;
}

int uplink_fmt_status(char *out, size_t cap, bool online, const char *version)
{
	struct jbuf b;

	jb_init(&b, out, cap);
	jb_printf(&b, "{\"state\":\"%s\",\"version\":", online ? "online" : "offline");
	jb_str(&b, version ? version : "");
	jb_raw(&b, "}");
	return b.overflow ? -1 : (int)b.len;
}

long uplink_cert_days_left(const char *cert_path)
{
	FILE *f = fopen(cert_path, "re");
	X509 *x;
	int days = 0, secs = 0;
	long r = -1;

	if (!f)
		return -1;
	x = PEM_read_X509(f, NULL, NULL, NULL);
	fclose(f);
	if (!x)
		return -1;
	if (ASN1_TIME_diff(&days, &secs, NULL, X509_get0_notAfter(x)) == 1)
		r = days;
	X509_free(x);
	return r;
}

#ifdef GATEWAYD_WITH_MQTT

static void flush_queue(struct uplink *u)
{
	const struct uplink_msg *m;

	while (u->connected && (m = uq_peek(&u->q)) != NULL) {
		if (mosquitto_publish(u->mosq, NULL, m->topic, (int)strlen(m->payload), m->payload,
				      m->qos, false) != MOSQ_ERR_SUCCESS)
			break;
		u->published++;
		uq_pop(&u->q);
	}
}

static void update_events(struct uplink *u)
{
	uint32_t ev = EPOLLIN;

	if (u->sock < 0)
		return;
	if (mosquitto_want_write(u->mosq))
		ev |= EPOLLOUT;
	(void)loop_mod_fd(u->loop, u->sock, ev);
}

static void sock_cb(void *ctx, uint32_t events)
{
	struct uplink *u = ctx;
	int rc = MOSQ_ERR_SUCCESS;

	if (events & (EPOLLIN | EPOLLHUP | EPOLLERR))
		rc = mosquitto_loop_read(u->mosq, 1);
	if (rc == MOSQ_ERR_SUCCESS && (events & EPOLLOUT))
		rc = mosquitto_loop_write(u->mosq, 1);
	if (rc != MOSQ_ERR_SUCCESS) {
		loop_del_fd(u->loop, u->sock);
		u->sock = -1;
		u->connected = false;
		return;
	}
	update_events(u);
}

static void try_connect(struct uplink *u)
{
	if (mosquitto_connect_async(u->mosq, u->cfg.host, u->cfg.port, 30) != MOSQ_ERR_SUCCESS)
		return;
	u->sock = mosquitto_socket(u->mosq);
	if (u->sock >= 0 && loop_add_fd(u->loop, u->sock, EPOLLIN | EPOLLOUT, sock_cb, u) < 0)
		u->sock = -1;
	u->reconnects++;
}

static void misc_cb(void *ctx)
{
	struct uplink *u = ctx;

	if (u->sock < 0) {
		try_connect(u);
		return;
	}
	(void)mosquitto_loop_misc(u->mosq);
	flush_queue(u);
	update_events(u);
}

static void on_connect(struct mosquitto *m, void *ctx, int rc)
{
	struct uplink *u = ctx;
	char topic[128], payload[128];

	(void)m;
	if (rc != 0) {
		gwlog(GWLOG_WARNING, 0, "uplink", "UPLINK_REFUSED", "broker refused: %s",
		      mosquitto_connack_string(rc));
		return;
	}
	u->connected = true;
	snprintf(topic, sizeof(topic), "tsn/%s/status", u->cfg.cn);
	(void)uplink_fmt_status(payload, sizeof(payload), true, u->cfg.version);
	(void)mosquitto_publish(u->mosq, NULL, topic, (int)strlen(payload), payload, 1, true);
	gwlog(GWLOG_INFO, 0, "uplink", "UPLINK_UP", "connected to %s:%d as %s", u->cfg.host,
	      u->cfg.port, u->cfg.cn);
	flush_queue(u);
}

static void on_disconnect(struct mosquitto *m, void *ctx, int rc)
{
	struct uplink *u = ctx;

	(void)m;
	u->connected = false;
	gwlog(GWLOG_WARNING, 0, "uplink", "UPLINK_DOWN", "disconnected (%d)", rc);
}

int uplink_start(struct uplink *u, struct loop *loop, const struct uplink_cfg *cfg)
{
	char topic[128], will[128];

	memset(u, 0, sizeof(*u));
	u->cfg = *cfg;
	u->loop = loop;
	u->sock = -1;
	uq_init(&u->q);
	if (!cfg->enabled)
		return 0;
	mosquitto_lib_init();
	u->mosq = mosquitto_new(cfg->cn, true, u);
	if (!u->mosq)
		return -ENOMEM;
	/* UP-MQ-01: verify the broker against the private MQTT CA only and
	 * present our certificate; TLS 1.2 at least, 1.3 preferred by OpenSSL */
	if (mosquitto_tls_set(u->mosq, cfg->ca, NULL, cfg->cert, cfg->key, NULL) !=
		    MOSQ_ERR_SUCCESS ||
	    mosquitto_tls_opts_set(u->mosq, 1, "tlsv1.2", NULL) != MOSQ_ERR_SUCCESS)
		return -EINVAL;
	snprintf(topic, sizeof(topic), "tsn/%s/status", cfg->cn);
	(void)uplink_fmt_status(will, sizeof(will), false, cfg->version);
	(void)mosquitto_will_set(u->mosq, topic, (int)strlen(will), will, 1, true);
	mosquitto_connect_callback_set(u->mosq, on_connect);
	mosquitto_disconnect_callback_set(u->mosq, on_disconnect);
	u->misc_timer = loop_timer_add(loop, 0, 1000000000ull, misc_cb, u);
	return 0;
}

void uplink_stop(struct uplink *u)
{
	if (!u->mosq)
		return;
	loop_timer_cancel(u->loop, u->misc_timer);
	if (u->sock >= 0)
		loop_del_fd(u->loop, u->sock);
	mosquitto_disconnect(u->mosq);
	mosquitto_destroy(u->mosq);
	mosquitto_lib_cleanup();
	u->mosq = NULL;
}

void uplink_publish(struct uplink *u, const char *suffix, const char *payload, int qos)
{
	char topic[128];

	if (!u->cfg.enabled)
		return;
	snprintf(topic, sizeof(topic), "tsn/%s/%s", u->cfg.cn, suffix);
	uq_push(&u->q, topic, payload, qos);
	flush_queue(u);
	update_events(u);
}

#else /* !GATEWAYD_WITH_MQTT */

int uplink_start(struct uplink *u, struct loop *loop, const struct uplink_cfg *cfg)
{
	memset(u, 0, sizeof(*u));
	u->cfg = *cfg;
	u->loop = loop;
	u->sock = -1;
	uq_init(&u->q);
	return cfg->enabled ? -ENOTSUP : 0;
}

void uplink_stop(struct uplink *u)
{
	(void)u;
}

void uplink_publish(struct uplink *u, const char *suffix, const char *payload, int qos)
{
	char topic[128];

	if (!u->cfg.enabled)
		return;
	snprintf(topic, sizeof(topic), "tsn/%s/%s", u->cfg.cn, suffix);
	uq_push(&u->q, topic, payload, qos);
}

#endif
