/* SPDX-License-Identifier: Apache-2.0 */
#include "uds_client.h"

#include <errno.h>
#include <string.h>
#include <sys/epoll.h>

#include "can_table.h"

#define NS_PER_MS 1000000u

static void finish(struct uds_client *c, enum uds_status st, const uint8_t *resp, size_t len)
{
	uds_done_cb cb = c->cb;
	void *ctx = c->ctx;

	loop_timer_cancel(c->loop, c->timer);
	c->timer = 0;
	c->busy = false;
	c->waiting_tx = false;
	if (c->tx_in_progress) {
		c->tx_in_progress = false;
		(void)loop_mod_fd(c->loop, c->port->ops->fd(c->port), EPOLLIN);
	}
	c->cb = NULL;
	if (cb)
		cb(ctx, st, resp, len);
}

static void on_timeout(void *ctx)
{
	struct uds_client *c = ctx;

	c->timer = 0;
	if (!c->busy)
		return;
	c->st.timeouts++;
	finish(c, UDS_TIMEOUT, NULL, 0);
}

static void arm(struct uds_client *c, uint32_t ms)
{
	int id;

	loop_timer_cancel(c->loop, c->timer);
	id = loop_timer_add(c->loop, (uint64_t)ms * NS_PER_MS, 0, on_timeout, c);
	if (id < 0) {
		/* No free timer slot (-ENOSPC): without a deadline the request
		 * would wait for a reply forever, so fail it now as a timeout the
		 * caller can retry rather than store a negative timer id. */
		c->timer = 0;
		c->st.timeouts++;
		finish(c, UDS_TIMEOUT, NULL, 0);
		return;
	}
	c->timer = id;
}

static void tester_present(void *ctx)
{
	struct uds_client *c = ctx;
	static const uint8_t tp[2] = {0x3E, 0x80};

	/* Every 2 s while the session is held, also while a response is
	 * awaited: a slow server (an emulated node writing flash, P2 raised,
	 * NRC 0x78 extensions) can otherwise outlast its S3 of 5 s; M13e saw a
	 * node drop its programming session mid-download. Only a request of
	 * ours still leaving the socket holds it back. */
	if (!c->session_active || c->waiting_tx || c->tx_in_progress)
		return;
	if (c->port->ops->send(c->port, tp, sizeof(tp)) == (ssize_t)sizeof(tp))
		c->st.tester_present++;
}

static uint32_t p2_floor_ms;

void uds_set_p2_floor(uint32_t ms)
{
	p2_floor_ms = ms;
}

static void apply_floor(struct uds_client *c)
{
	if (c->p2_ms < p2_floor_ms)
		c->p2_ms = p2_floor_ms;
	if (c->p2star_ms < p2_floor_ms)
		c->p2star_ms = p2_floor_ms;
}

void uds_init(struct uds_client *c, struct isotp_port *port, struct loop *loop)
{
	memset(c, 0, sizeof(*c));
	c->port = port;
	c->loop = loop;
	c->p2_ms = can_uds.p2_ms;
	c->p2star_ms = can_uds.p2star_ms;
	c->pending_limit_ms = UDS_PENDING_LIMIT_MS;
	apply_floor(c);
}

void uds_stop(struct uds_client *c)
{
	uds_set_session_active(c, false);
	if (c->busy)
		finish(c, UDS_CANCELLED, NULL, 0);
}

void uds_set_session_active(struct uds_client *c, bool active)
{
	c->session_active = active;
	if (active && c->tp_timer <= 0) {
		c->tp_timer = loop_timer_add(c->loop, (uint64_t)UDS_TESTER_PRESENT_MS * NS_PER_MS,
					     (uint64_t)UDS_TESTER_PRESENT_MS * NS_PER_MS,
					     tester_present, c);
	} else if (!active && c->tp_timer > 0) {
		loop_timer_cancel(c->loop, c->tp_timer);
		c->tp_timer = 0;
	}
}

static int transmit(struct uds_client *c)
{
	int fd = c->port->ops->fd(c->port);
	ssize_t n = c->port->ops->send(c->port, c->req, c->req_len);

	if (n == -EAGAIN) {
		/* The socket send buffer is full: a previous multi-frame PDU is
		 * still going out (spec 6.10 gotcha). Register EPOLLOUT and retry
		 * when the fd is writable (uds_on_event drives it); P2 starts when
		 * the request is actually accepted. */
		c->waiting_tx = true;
		if (fd >= 0)
			(void)loop_mod_fd(c->loop, fd, EPOLLIN | EPOLLOUT);
		arm(c, c->p2star_ms);
		return 0;
	}
	if (n < 0)
		return (int)n;
	c->waiting_tx = false;
	if (c->req_len > 7u && fd >= 0) {
		/* Multi-frame: write() only queued the PDU. The kernel socket
		 * reports EPOLLOUT once the last consecutive frame is out, and
		 * P2 runs from there (ISO 14229-2 P2 starts at the end of the
		 * request). Until then allow N_Bs per block plus P2*. */
		c->tx_in_progress = true;
		(void)loop_mod_fd(c->loop, fd, EPOLLIN | EPOLLOUT);
		arm(c, c->p2star_ms + UDS_TX_ALLOWANCE_MS);
		return 0;
	}
	/* Single frame accepted: drop any EPOLLOUT asked for on an earlier
	 * EAGAIN and wait for the reply. */
	if (fd >= 0)
		(void)loop_mod_fd(c->loop, fd, EPOLLIN);
	c->first_sent_ns = c->loop->now();
	arm(c, c->p2_ms);
	return 0;
}

static void tx_complete(struct uds_client *c)
{
	c->tx_in_progress = false;
	(void)loop_mod_fd(c->loop, c->port->ops->fd(c->port), EPOLLIN);
	c->first_sent_ns = c->loop->now();
	arm(c, c->p2_ms);
}

int uds_request(struct uds_client *c, const uint8_t *req, size_t len, uds_done_cb cb, void *ctx)
{
	int rc;

	if (c->busy)
		return -EBUSY;
	if (len == 0 || len > ISOTP_MAX_PDU)
		return -EINVAL;
	memcpy(c->req, req, len);
	c->req_len = len;
	c->cb = cb;
	c->ctx = ctx;
	c->busy = true;
	c->st.requests++;
	rc = transmit(c);
	if (rc < 0) {
		c->busy = false;
		c->cb = NULL;
		return rc;
	}
	return 0;
}

void uds_apply_session_timing(struct uds_client *c, const uint8_t *resp, size_t len)
{
	if (len >= 6 && resp[0] == 0x50) {
		uint32_t p2 = ((uint32_t)resp[2] << 8) | resp[3];
		uint32_t p2s = (((uint32_t)resp[4] << 8) | resp[5]) * 10u;

		if (p2 != 0)
			c->p2_ms = p2;
		if (p2s != 0)
			c->p2star_ms = p2s;
	} else {
		c->p2_ms = can_uds.p2_ms; /* absent: contract defaults */
		c->p2star_ms = can_uds.p2star_ms;
	}
	apply_floor(c);
}

/* Bytes a positive response echoes after the response SID, which identify
 * which request it answers: the 2-byte DID for 0x22, the routine control
 * type plus 2-byte routine id for 0x31, the session sub-function for 0x10.
 * Other services (0x34, 0x37) echo nothing fixed, and 0x36's block counter
 * is matched by the updater, so those stay matched by SID alone. */
static size_t positive_echo_len(uint8_t sid)
{
	switch (sid) {
	case 0x22: return 2;
	case 0x31: return 3;
	case 0x10: return 1;
	default: return 0;
	}
}

static void handle_pdu(struct uds_client *c, const uint8_t *r, size_t n)
{
	uint8_t sid = c->req[0];

	if (!c->busy || n == 0) {
		c->st.unexpected++;
		return;
	}
	if (r[0] == UDS_NEG_RESPONSE && n >= 3 && r[1] == sid) {
		if (r[2] == UDS_NRC_RESPONSE_PENDING) {
			uint64_t waited = (c->loop->now() - c->first_sent_ns) / NS_PER_MS;

			c->st.pending_78++;
			if (waited >= c->pending_limit_ms) {
				c->st.timeouts++;
				finish(c, UDS_TIMEOUT, r, n);
				return;
			}
			/* An extension, not an error, but never past the 60 s total
			 * from the request: cap the next wait at the time remaining so
			 * the limit is 60 s, not 60 s plus a last P2*. */
			{
				uint32_t remaining = c->pending_limit_ms - (uint32_t)waited;

				arm(c, c->p2star_ms < remaining ? c->p2star_ms : remaining);
			}
			return;
		}
		c->st.negative++;
		finish(c, UDS_NEGATIVE, r, n);
		return;
	}
	if (r[0] == (uint8_t)(sid + 0x40u)) {
		size_t echo = positive_echo_len(sid);

		/* A positive response whose echoed DID, routine id or sub-function
		 * does not match our request is a stale reply to an earlier one
		 * (ISO 14229-1 has servers echo these). Count it and keep waiting,
		 * rather than completing this request with the wrong answer. */
		if (echo && (n < 1u + echo || memcmp(&r[1], &c->req[1], echo) != 0)) {
			c->st.unexpected++;
			return;
		}
		c->st.last_tx_err = 0; /* a reply arrived: clear any stale send error */
		c->st.positive++;
		finish(c, UDS_OK, r, n);
		return;
	}
	/* 7F 3E xx for a suppressed TesterPresent, or another tester's traffic.
	 * Counted and ignored, not aborted (spec 6.10): a single tester is
	 * assumed, and both those and a stale echo of our own earlier request
	 * are benign. The abort half of 6.10 is a deliberate deviation,
	 * recorded in docs/uds-tester.md section 5. */
	c->st.unexpected++;
}

void uds_on_event(struct uds_client *c, uint32_t events)
{
	if (c->busy && c->tx_in_progress && (events & EPOLLOUT))
		tx_complete(c);
	if (c->busy && c->waiting_tx) {
		int rc = transmit(c);

		if (rc < 0) {
			finish(c, UDS_TX_ERROR, NULL, 0);
			return;
		}
	}
	for (;;) {
		ssize_t n = c->port->ops->recv(c->port, c->rx, sizeof(c->rx));

		/* (the kernel may also report the failed send as EPOLLOUT first,
		 * so tx_in_progress can already be clear here) */
		if (n < 0 && c->busy) {
			/* Fail the in-flight request now, as a timeout the caller
			 * retries; before, the error was read and dropped and the
			 * request waited P2* before "no response". Only -ECOMM is a
			 * lost send (the receiver sent no flow control within N_Bs,
			 * so our frames did not reach it); receive-side errors such
			 * as ETIMEDOUT, EILSEQ and EBADMSG are not counted in
			 * tx_lost or recorded in last_tx_err. */
			if (n == -ECOMM) {
				c->st.tx_lost++;
				c->st.last_tx_err = (int)n;
			}
			c->tx_in_progress = false;
			(void)loop_mod_fd(c->loop, c->port->ops->fd(c->port), EPOLLIN);
			c->st.timeouts++;
			finish(c, UDS_TIMEOUT, NULL, 0);
			return;
		}
		if (n <= 0)
			break;
		handle_pdu(c, c->rx, (size_t)n);
	}
}

const char *uds_nrc_name(uint8_t nrc)
{
	switch (nrc) {
	case 0x10: return "generalReject";
	case 0x11: return "serviceNotSupported";
	case 0x12: return "subFunctionNotSupported";
	case 0x13: return "incorrectMessageLengthOrInvalidFormat";
	case 0x21: return "busyRepeatRequest";
	case 0x22: return "conditionsNotCorrect";
	case 0x24: return "requestSequenceError";
	case 0x31: return "requestOutOfRange";
	case 0x33: return "securityAccessDenied";
	case 0x35: return "invalidKey";
	case 0x70: return "uploadDownloadNotAccepted";
	case 0x71: return "transferDataSuspended";
	case 0x72: return "generalProgrammingFailure";
	case 0x73: return "wrongBlockSequenceCounter";
	case 0x78: return "requestCorrectlyReceivedResponsePending";
	case 0x7E: return "subFunctionNotSupportedInActiveSession";
	case 0x7F: return "serviceNotSupportedInActiveSession";
	case 0x93: return "voltageTooLow";
	default: return "unknown";
	}
}
