/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Optional MQTT uplink with mutual TLS (spec 6.13).
 *
 * Topics: tsn/<gateway-cn>/status (retained online/offline, also the last
 * will), tsn/<gateway-cn>/node/<n>/telemetry (QoS 0, every 10 s per node),
 * tsn/<gateway-cn>/events (QoS 1). Payloads are compact JSON built here and
 * checked by T-HOST-23.
 *
 * The broker is never allowed to block the loop (UP-MQ-07): the client's
 * socket is in the epoll set, all calls are non-blocking, and events wait in
 * a bounded queue while the broker is away (oldest dropped and counted).
 */
#ifndef GW_UPLINK_H
#define GW_UPLINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "loop.h"

#define UPLINK_QUEUE 64
#define UPLINK_MSG_MAX 768
#define UPLINK_TELEMETRY_PERIOD_S 10

struct uplink_msg {
	char topic[128];
	char payload[UPLINK_MSG_MAX];
	int qos;
};

struct uplink_queue {
	struct uplink_msg m[UPLINK_QUEUE];
	unsigned int head;
	unsigned int len;
	uint64_t dropped;
};

void uq_init(struct uplink_queue *q);
/* Append; when full the oldest message is dropped and counted. */
void uq_push(struct uplink_queue *q, const char *topic, const char *payload, int qos);
const struct uplink_msg *uq_peek(const struct uplink_queue *q);
void uq_pop(struct uplink_queue *q);

/* Payloads. Return the length, or -1 if cap is too small. */
int uplink_fmt_telemetry(char *out, size_t cap, uint8_t node, uint64_t ts_s,
			 const char *const names[], const double values[], size_t n);
int uplink_fmt_event(char *out, size_t cap, uint64_t ts_s, int node, const char *type,
		     const char *detail);
int uplink_fmt_status(char *out, size_t cap, bool online, const char *version);

struct uplink_cfg {
	bool enabled;
	char host[128];
	int port;
	char cn[64];        /* gw-xxxxxxxx; also the MQTT username via the cert */
	char ca[256];       /* MQTT CA chain the broker certificate must chain to */
	char cert[256];     /* client certificate chain, leaf first */
	char key[256];      /* client private key, generated on the device */
	char version[64];
};

struct mosquitto;
struct uplink {
	struct uplink_cfg cfg;
	struct uplink_queue q;
	struct mosquitto *mosq;
	struct loop *loop;
	int sock;
	bool connected;
	uint64_t reconnects;
	uint64_t published;
	int misc_timer;
};

int uplink_start(struct uplink *u, struct loop *loop, const struct uplink_cfg *cfg);
void uplink_stop(struct uplink *u);
/* Queue a message; it goes out when the connection allows. */
void uplink_publish(struct uplink *u, const char *topic_suffix, const char *payload, int qos);
/* Days until the client certificate expires (UP-MQ-04), or -1. */
long uplink_cert_days_left(const char *cert_path);

#endif /* GW_UPLINK_H */
