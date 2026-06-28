/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UDS request/response engine (ISO 14229-1) over one ISO-TP port, driven by
 * the event loop.
 *
 * - One request in flight. Its deadline is P2 after the request is sent;
 *   NRC 0x78 (responsePending) moves the deadline to P2* from that response,
 *   as often as the server sends it, up to a total wait limit (GW-UDS-03).
 * - P2 and P2* start at the contract values (50 ms, 5,000 ms) and are
 *   replaced by the values in a 0x50 positive response.
 * - TesterPresent 3E 80 every 2 s while a non-default session is active,
 *   also while a response is awaited, but not while a request of ours is
 *   still leaving the socket (GW-UDS-04). Keeping the session alive during
 *   a long wait is a deviation from GW-UDS-04's literal "no request in
 *   flight", recorded in docs/uds-tester.md section 5.
 * - A response for a different service is counted and ignored, not aborted:
 *   one tester on the bus is assumed (spec 6.10; the abort half of 6.10 is
 *   the deviation in docs/uds-tester.md section 5).
 * - Timings in the requirements are for the real node; nothing here is
 *   shortened for the emulator (emulator-first plan, rule 5).
 */
#ifndef GW_UDS_CLIENT_H
#define GW_UDS_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "isotp_port.h"
#include "loop.h"

#define UDS_NRC_RESPONSE_PENDING 0x78u
#define UDS_NEG_RESPONSE 0x7Fu
#define UDS_TESTER_PRESENT_MS 2000u
#define UDS_PENDING_LIMIT_MS 60000u
#define UDS_TX_ALLOWANCE_MS 5000u /* sending a 4095-byte PDU at BS 8, STmin 1 ms */

enum uds_status {
	UDS_OK = 0,   /* positive response in resp */
	UDS_NEGATIVE, /* resp = 7F sid nrc */
	UDS_TIMEOUT,  /* no (final) response in time */
	UDS_TX_ERROR, /* the port refused the request */
	UDS_CANCELLED,
};

typedef void (*uds_done_cb)(void *ctx, enum uds_status st, const uint8_t *resp, size_t len);

struct uds_stats {
	uint32_t requests;
	uint32_t positive;
	uint32_t negative;
	uint32_t timeouts;
	uint32_t pending_78;
	uint32_t unexpected;
	uint32_t tester_present;
	uint32_t tx_lost;   /* ISO-TP send failed: no flow control (ECOMM) */
	int last_tx_err;    /* -errno of the last such failure, 0 if none */
};

struct uds_client {
	struct isotp_port *port;
	struct loop *loop;
	uint32_t p2_ms;
	uint32_t p2star_ms;
	uint32_t pending_limit_ms;
	bool busy;
	bool waiting_tx;     /* send returned -EAGAIN, retry on EPOLLOUT */
	bool tx_in_progress; /* multi-frame PDU still leaving */
	uint8_t req[ISOTP_MAX_PDU];
	size_t req_len;
	uint64_t first_sent_ns;
	int timer;
	uds_done_cb cb;
	void *ctx;
	bool session_active; /* non-default session: TesterPresent runs */
	int tp_timer;
	struct uds_stats st;
	uint8_t rx[ISOTP_MAX_PDU];
};

void uds_init(struct uds_client *c, struct isotp_port *port, struct loop *loop);
void uds_stop(struct uds_client *c);

int uds_request(struct uds_client *c, const uint8_t *req, size_t len, uds_done_cb cb, void *ctx);
/* Call when the port's fd is readable (or writable after -EAGAIN). */
void uds_on_event(struct uds_client *c, uint32_t events);

/* Start or stop the TesterPresent keep-alive. */
void uds_set_session_active(struct uds_client *c, bool active);

/* Parse P2/P2* from a 0x50 positive response (50 ss P2hi P2lo P2*hi P2*lo,
 * P2* in units of 10 ms) and apply them. */
void uds_apply_session_timing(struct uds_client *c, const uint8_t *resp, size_t len);
/* A lower bound for both P2 and P2* in every client (config uds_p2_min_ms,
 * 0 = none): apply_floor() raises whichever announced value is below it, so
 * the floor also lifts P2* when it exceeds the announced P2*. For emulated
 * nodes, which run below real time; on the bench the contract value and the
 * node's announced timings apply unchanged. */
void uds_set_p2_floor(uint32_t ms);

const char *uds_nrc_name(uint8_t nrc);

#endif /* GW_UDS_CLIENT_H */
