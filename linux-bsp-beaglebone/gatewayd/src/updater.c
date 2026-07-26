/* SPDX-License-Identifier: Apache-2.0 */
#include "updater.h"
#include "gwlog.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "image.h"
#include "tsn_layout.h"

#define NS_PER_MS 1000000ull

static void step(struct updater *u);
static void on_resp(void *ctx, enum uds_status st, const uint8_t *r, size_t n);

enum nrc_action upd_nrc_action(uint8_t nrc)
{
	switch (nrc) {
	case 0x78: return NRC_WAIT;	  /* handled inside the UDS client */
	case 0x21: return NRC_RETRY_BUSY; /* busyRepeatRequest: same request after 100 ms */
	default:
		/* 0x10 0x11 0x12 0x13 0x22 0x24 0x31 0x33 0x70 0x71 0x72 0x73
		 * 0x7E 0x7F 0x93 and anything unknown: no safe way to continue */
		return NRC_ABORT;
	}
}

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void finish(struct updater *u, enum upd_state final, enum upd_result res)
{
	loop_timer_cancel(u->loop, u->timer);
	u->timer = 0;
	uds_set_session_active(&u->uds, false);
	u->state = final;
	u->result = res;
	u->finished_ns = u->loop->now();
	if (u->done)
		u->done(u->ctx, u);
}

static void abort_reset(struct updater *u, const char *why)
{
	static const uint8_t reset[2] = {0x11, 0x01};

	snprintf(u->why, sizeof(u->why), "%s", why);
	uds_set_session_active(&u->uds, false);
	u->state = UPD_ABORT_RESET;
	/* GW-UDS-08: the node reboots into its last good slot; repo 2 never
	 * boots an incomplete or unverified slot. */
	if (u->uds.busy) {
		u->uds.cb = NULL; /* drop the cancelled request silently */
		uds_stop(&u->uds);
	}
	if (uds_request(&u->uds, reset, sizeof(reset), on_resp, u) < 0)
		finish(u, UPD_FAILED, UPD_RES_FAILED);
}

static int send(struct updater *u, const uint8_t *req, size_t len)
{
	int rc = uds_request(&u->uds, req, len, on_resp, u);

	if (rc < 0)
		abort_reset(u, "request could not be sent");
	return rc;
}

static void send_block(struct updater *u)
{
	static uint8_t req[2 + UPD_MAX_BLOCK];
	uint32_t n = u->sum.image_len - u->offset;

	if (n > u->block_len)
		n = u->block_len;
	req[0] = 0x36;
	req[1] = u->bsc;
	memcpy(&req[2], &u->img[u->offset], n);
	(void)send(u, req, 2u + n);
}

static void timer_cb(void *ctx)
{
	struct updater *u = ctx;

	u->timer = 0;
	step(u); /* re-issue the request of the current state */
}

static void later(struct updater *u, uint32_t ms)
{
	loop_timer_cancel(u->loop, u->timer);
	u->timer = loop_timer_add(u->loop, (uint64_t)ms * NS_PER_MS, 0, timer_cb, u);
}

/* Issue the request belonging to the current state. */
static void step(struct updater *u)
{
	uint8_t req[16];

	switch (u->state) {
	case UPD_READ_MODE:
	case UPD_READ_MODE2:
		req[0] = 0x22;
		req[1] = 0xFD;
		req[2] = 0x10;
		(void)send(u, req, 3);
		break;
	case UPD_READ_STATE:
	case UPD_CONFIRM:
		req[0] = 0x22;
		req[1] = 0xFD;
		req[2] = 0x00;
		(void)send(u, req, 3);
		break;
	case UPD_SESSION:
		req[0] = 0x10;
		req[1] = 0x02;
		(void)send(u, req, 2);
		break;
	case UPD_ERASE:
		req[0] = 0x31;
		req[1] = 0x01;
		req[2] = 0xFF;
		req[3] = 0x00;
		if (u->bootloader_server) {
			req[4] = 0x44;
			put_be32(&req[5], u->sum.slot_base);
			put_be32(&req[9], TSN_SLOT_AB_SIZE);
			(void)send(u, req, 13);
		} else {
			(void)send(u, req, 4);
		}
		break;
	case UPD_DOWNLOAD_REQ:
		req[0] = 0x34;
		req[1] = 0x00;
		req[2] = 0x44;
		put_be32(&req[3], u->sum.slot_base);
		put_be32(&req[7], u->sum.image_len);
		(void)send(u, req, 11);
		break;
	case UPD_TRANSFER: send_block(u); break;
	case UPD_TRANSFER_EXIT:
		req[0] = 0x37;
		(void)send(u, req, 1);
		break;
	case UPD_CHECK:
		req[0] = 0x31;
		req[1] = 0x01;
		req[2] = 0xFF;
		req[3] = 0x01;
		(void)send(u, req, 4);
		break;
	case UPD_RESET:
	case UPD_COMMIT:
		req[0] = 0x11;
		req[1] = 0x01;
		(void)send(u, req, 2);
		break;
	default: break;
	}
}

static void go(struct updater *u, enum upd_state s)
{
	u->state = s;
	u->retries = 0;
	u->busy_retries = 0;
	step(u);
}

/* The confirm window ended without success. Only a node seen on its old
 * slot in application mode has rolled back; a node that never answered, or
 * that answers from the bootloader (0xFD00 mode non-zero, recovery), has
 * failed, and the reason says which. */
static void confirm_expired(struct updater *u)
{
	if (u->after_valid && u->after.mode != 0) {
		snprintf(
			u->why, sizeof(u->why),
			"node in bootloader mode %u (running slot 0x%02X) after the confirm window",
			u->after.mode, u->after.running_slot);
		finish(u, UPD_FAILED, UPD_RES_FAILED);
	} else if (u->seen_old_slot) {
		snprintf(u->why, sizeof(u->why), "node %s the old slot after the confirm window",
			 u->seen_new_slot ? "is back on" : "still runs");
		finish(u, UPD_DONE, UPD_RES_ROLLED_BACK);
	} else if (u->confirm_replies == 0) {
		snprintf(u->why, sizeof(u->why), "no answer from the node in %u s after the reset",
			 u->confirm_timeout_s);
		finish(u, UPD_FAILED, UPD_RES_FAILED);
	} else if (!u->after_valid) {
		snprintf(u->why, sizeof(u->why),
			 "no valid DID 0xFD00 answer in %u s after the reset",
			 u->confirm_timeout_s);
		finish(u, UPD_FAILED, UPD_RES_FAILED);
	} else if (u->commit_refusals > 0) {
		snprintf(u->why, sizeof(u->why),
			 "no confirmation in %u s: the commit reset was refused %d times, NRC "
			 "0x%02X",
			 u->confirm_timeout_s, u->commit_refusals, u->last_nrc);
		finish(u, UPD_FAILED, UPD_RES_FAILED);
	} else {
		snprintf(u->why, sizeof(u->why), "no confirmation in %u s", u->confirm_timeout_s);
		finish(u, UPD_FAILED, UPD_RES_FAILED);
	}
}

static void confirm_poll(struct updater *u)
{
	if (u->loop->now() >= u->confirm_deadline_ns) {
		confirm_expired(u);
		return;
	}
	later(u, UPD_CONFIRM_POLL_MS);
}

static void handle_confirm(struct updater *u, const uint8_t *r, size_t n)
{
	struct node_boot_state s;
	bool on_old;

	u->confirm_replies++;
	if (n < 3 || node_boot_state_parse(&r[3], n - 3, &s) < 0) {
		confirm_poll(u);
		return;
	}
	u->after = s;
	u->after_valid = true;
	/* the old slot, running in application mode */
	on_old = s.mode == 0 && s.running_slot != TSN_SLOT_NONE &&
		 s.running_slot != u->target_slot && s.running_slot == u->before.running_slot;
	if (on_old)
		u->seen_old_slot = true;
	if (s.running_slot == u->target_slot && s.mode == 0) {
		u->seen_new_slot = true;
		/* Success as repo 2's uds-contract.md section 5 step 15 states it:
		 * the slot is CONFIRMED and active, with the image's version. */
		if (s.slot_state[u->target_slot] == NODE_SLOT_CONFIRMED &&
		    s.active_slot == u->target_slot &&
		    s.version[u->target_slot] == u->sum.version) {
			snprintf(u->why, sizeof(u->why), "slot %c confirmed",
				 u->target_slot == TSN_SLOT_A ? 'A' : 'B');
			finish(u, UPD_DONE, UPD_RES_SUCCESS); /* GW-UDS-10 */
			return;
		}
		/* Still the trial boot: once the image has asked to be confirmed,
		 * reset the node so the bootloader commits the slot. */
		if (s.slot_state[u->target_slot] == NODE_SLOT_TRIAL && !u->commit_sent &&
		    ((s.flags & NODE_FLAG_CONFIRM_REQ) != 0 || /* repo 2 v0.2.1 */
		     (u->confirm_requested &&		       /* NODE_STATUS fallback */
		      u->confirm_requested(u->confirm_ctx, u->node, u->mark_at_reset)))) {
			u->commit_sent = true;
			gwlog(GWLOG_NOTICE, u->node, "uds", "UPDATE_COMMIT",
			      "node %u trial image asked to be confirmed; reset to commit slot %c",
			      u->node, u->target_slot == TSN_SLOT_A ? 'A' : 'B');
			go(u, UPD_COMMIT);
			return;
		}
	} else if (u->seen_new_slot && on_old && (s.flags & NODE_FLAG_TRIAL) == 0) {
		snprintf(u->why, sizeof(u->why), "node rolled back, reason 0x%02X", s.last_reason);
		finish(u, UPD_DONE, UPD_RES_ROLLED_BACK);
		return;
	}
	confirm_poll(u);
}

static void handle_ok(struct updater *u, const uint8_t *r, size_t n)
{
	switch (u->state) {
	case UPD_READ_MODE: go(u, UPD_READ_STATE); break;
	case UPD_READ_STATE: {
		const uint8_t *chosen = NULL;
		int rc = -EPERM;

		if (n < 3 + 32 || node_boot_state_parse(&r[3], n - 3, &u->before) < 0) {
			abort_reset(u, "malformed DID 0xFD00");
			return;
		}
		u->state = UPD_VERIFY_NODE;
		/* pick the build for the inactive slot, then the node checks */
		for (unsigned int i = 0; i < 2 && !chosen; i++) {
			if (!u->cand[i])
				continue;
			rc = imgverify_for_node(u->cand[i], u->cand_len[i], u->keys, &u->before,
						&u->sum);
			if (rc == 0)
				chosen = u->cand[i];
			else if (u->sum.reason != RSN_SLOT_MISMATCH)
				break; /* the right slot's build, but it fails a check */
		}
		if (!chosen) {
			snprintf(u->why, sizeof(u->why), "rejected for node %u: %s", u->node,
				 img_reason_name(u->sum.reason));
			finish(u, UPD_REJECTED, UPD_RES_REJECTED); /* no session change */
			return;
		}
		u->img = chosen;
		u->target_slot = u->sum.slot_id;
		go(u, UPD_SESSION);
		break;
	}
	case UPD_SESSION:
		uds_apply_session_timing(&u->uds, r, n); /* GW-UDS-03 */
		uds_set_session_active(&u->uds, true);	 /* GW-UDS-04 */
		go(u, UPD_READ_MODE2);
		break;
	case UPD_READ_MODE2:
		u->bootloader_server = n >= 4 && r[3] != 0x00;
		go(u, UPD_ERASE);
		break;
	case UPD_ERASE:
		if (n >= 5 && r[4] != 0x00) {
			abort_reset(u, "erase routine reported failure");
			return;
		}
		go(u, UPD_DOWNLOAD_REQ);
		break;
	case UPD_DOWNLOAD_REQ: {
		unsigned int lfid_len = n >= 2 ? (unsigned int)(r[1] >> 4) : 0;
		uint32_t max = 0;

		if (lfid_len == 0 || lfid_len > 4 || n < 2u + lfid_len) {
			abort_reset(u, "malformed 0x74 response");
			return;
		}
		for (unsigned int k = 0; k < lfid_len; k++)
			max = (max << 8) | r[2 + k];
		if (max < 3) {
			abort_reset(u, "maxNumberOfBlockLength too small");
			return;
		}
		/* GW-UDS-05: the length counts SID and bsc; cap at one classic
		 * ISO-TP PDU */
		u->block_len = max - 2u;
		if (u->block_len > UPD_MAX_BLOCK)
			u->block_len = UPD_MAX_BLOCK;
		u->offset = 0;
		u->bsc = 0x01; /* GW-UDS-06 */
		u->blocks_sent = 0;
		u->blocks_total = (u->sum.image_len + u->block_len - 1u) / u->block_len;
		go(u, UPD_TRANSFER);
		break;
	}
	case UPD_TRANSFER:
		if (n < 2 || r[1] != u->bsc) {
			/* an answer for another block: send this one again */
			if (++u->retries > UPD_MAX_RETRIES) {
				abort_reset(u, "block sequence counter mismatch");
				return;
			}
			step(u);
			return;
		}
		u->offset += u->offset + u->block_len > u->sum.image_len
				     ? u->sum.image_len - u->offset
				     : u->block_len;
		u->blocks_sent++;
		u->bsc = (uint8_t)(u->bsc + 1u); /* wraps 0xFF -> 0x00 */
		if (u->offset >= u->sum.image_len)
			go(u, UPD_TRANSFER_EXIT);
		else
			go(u, UPD_TRANSFER);
		break;
	case UPD_TRANSFER_EXIT:
		if (n >= 5) {
			uint32_t crc = ((uint32_t)r[1] << 24) | ((uint32_t)r[2] << 16) |
				       ((uint32_t)r[3] << 8) | r[4];

			if (crc != u->sum.crc32) {
				abort_reset(u, "CRC-32 of the received image differs");
				return;
			}
		}
		go(u, UPD_CHECK);
		break;
	case UPD_CHECK:
		u->check_status = n >= 5 ? r[4] : 0xFF;
		if (u->check_status != 0x00) {
			char why[64];

			snprintf(why, sizeof(why), "node check 0xFF01 failed, status 0x%02X",
				 u->check_status);
			abort_reset(u, why);
			return;
		}
		go(u, UPD_RESET);
		break;
	case UPD_RESET:
		uds_set_session_active(&u->uds, false);
		if (u->status_mark)
			u->mark_at_reset = u->status_mark(u->confirm_ctx, u->node);
		u->state = UPD_CONFIRM;
		u->confirm_deadline_ns =
			u->loop->now() + (uint64_t)u->confirm_timeout_s * 1000000000ull;
		later(u, UPD_CONFIRM_POLL_MS);
		break;
	case UPD_CONFIRM: handle_confirm(u, r, n); break;
	case UPD_COMMIT:
		u->state = UPD_CONFIRM; /* the deadline keeps running */
		later(u, UPD_CONFIRM_POLL_MS);
		break;
	case UPD_ABORT_RESET: finish(u, UPD_FAILED, UPD_RES_FAILED); break;
	default: break;
	}
}

static void on_resp(void *ctx, enum uds_status st, const uint8_t *r, size_t n)
{
	struct updater *u = ctx;

	if (u->state == UPD_ABORT_RESET) {
		finish(u, UPD_FAILED, UPD_RES_FAILED); /* whatever the reset said */
		return;
	}
	if (u->state == UPD_COMMIT && st == UDS_NEGATIVE) {
		/* The node answered, so it did not reset and the slot is still
		 * TRIAL: ask again at a later poll that still shows the request,
		 * at most UPD_MAX_RETRIES more times within the confirm window. */
		u->last_nrc = n >= 3 ? r[2] : 0;
		u->commit_refusals++;
		gwlog(GWLOG_WARNING, u->node, "uds", "UPDATE_COMMIT",
		      "node %u refused the commit reset: NRC 0x%02X %s (%d of %d)", u->node,
		      u->last_nrc, uds_nrc_name(u->last_nrc), u->commit_refusals,
		      1 + UPD_MAX_RETRIES);
		if (u->commit_refusals <= UPD_MAX_RETRIES)
			u->commit_sent = false;
		u->state = UPD_CONFIRM;
		confirm_poll(u);
		return;
	}
	if ((u->state == UPD_CONFIRM || u->state == UPD_COMMIT) && st != UDS_OK) {
		if (u->state == UPD_CONFIRM && st == UDS_NEGATIVE)
			u->confirm_replies++; /* it answers, if not with 0xFD00 */
		u->state = UPD_CONFIRM;	      /* a reset may cut its own reply */
		confirm_poll(u);	      /* the node is rebooting: keep asking */
		return;
	}
	switch (st) {
	case UDS_OK: handle_ok(u, r, n); return;
	case UDS_NEGATIVE:
		u->last_nrc = n >= 3 ? r[2] : 0;
		/* Repo 2's contract defines 0xFD10, but repo 3's application does
		 * not implement it (docs/uds-tester.md difference 8, found by
		 * M13e): it answers NRC 0x31. Only an application server lacks
		 * 0xFD10, and the mode is also byte 0 of 0xFD00, read next. */
		/* NRC 0x7F mid-download: the node reset and lost the programming
		 * session (a power cut, or the bootloader's recovery server, where
		 * 31, 34, 36 and 37 need 10 02 first). An interrupted transfer has
		 * no resume: restart at the erase (repo 2's uds-contract.md step
		 * 7). The node may have come back in another state (the other
		 * slot running, or recovery), so start over at READ_MODE: 0xFD10
		 * and 0xFD00 are read again and the inactive slot and its build
		 * chosen again before 10 02. */
		if (u->last_nrc == 0x7F && u->restarts < UPD_MAX_RESTARTS &&
		    (u->state == UPD_ERASE || u->state == UPD_DOWNLOAD_REQ ||
		     u->state == UPD_TRANSFER || u->state == UPD_TRANSFER_EXIT ||
		     u->state == UPD_CHECK)) {
			u->restarts++;
			gwlog(GWLOG_WARNING, u->node, "uds", "SESSION_LOST",
			      "node %u lost the programming session in %s; reading its state "
			      "again (restart %d of %d)",
			      u->node, upd_state_name(u->state), u->restarts, UPD_MAX_RESTARTS);
			uds_set_session_active(&u->uds, false);
			go(u, UPD_READ_MODE);
			return;
		}
		if (u->last_nrc == 0x31 &&
		    (u->state == UPD_READ_MODE || u->state == UPD_READ_MODE2))
			gwlog(GWLOG_WARNING, u->node, "uds", "FD10_MISSING",
			      "node %u answered 22 FD10 with NRC 0x31; taken as an application "
			      "server (the contract requires 0xFD10)",
			      u->node);
		if (u->last_nrc == 0x31 && u->state == UPD_READ_MODE) {
			go(u, UPD_READ_STATE);
			return;
		}
		if (u->last_nrc == 0x31 && u->state == UPD_READ_MODE2) {
			u->bootloader_server = false;
			go(u, UPD_ERASE);
			return;
		}
		if (upd_nrc_action(u->last_nrc) == NRC_RETRY_BUSY &&
		    ++u->busy_retries <= UPD_BUSY_RETRIES) {
			later(u, UPD_BUSY_RETRY_MS);
			return;
		}
		{
			char why[80];

			snprintf(why, sizeof(why), "NRC 0x%02X %s in %s", u->last_nrc,
				 uds_nrc_name(u->last_nrc), upd_state_name(u->state));
			abort_reset(u, why);
		}
		return;
	case UDS_TIMEOUT:
		if (u->state == UPD_RESET) {
			/* the node may reset before its reply leaves: confirm */
			handle_ok(u, NULL, 0);
			return;
		}
		if (++u->retries <= UPD_MAX_RETRIES) {
			step(u); /* same request; for 0x36 the same bsc */
			return;
		}
		{
			char why[96];

			/* say which side lost it: our frames (no flow control) or
			 * the node's reply */
			if (u->uds.st.last_tx_err == -ECOMM)
				snprintf(why, sizeof(why),
					 "no response in %s (%u sends without flow "
					 "control from the node, ECOMM)",
					 upd_state_name(u->state), u->uds.st.tx_lost);
			else
				snprintf(why, sizeof(why), "no response in %s",
					 upd_state_name(u->state));
			abort_reset(u, why);
		}
		return;
	default: abort_reset(u, "transport error"); return;
	}
}

int updater_start(struct updater *u, uint8_t node, struct loop *loop, struct isotp_port *port,
		  const struct keyset *keys, const uint8_t *const imgs[], const size_t lens[],
		  unsigned int n_imgs, uint32_t confirm_timeout_s, upd_done_cb done, void *ctx)
{
	memset(u, 0, sizeof(*u));
	u->node = node;
	u->loop = loop;
	u->port = port;
	u->keys = keys;
	u->done = done;
	u->ctx = ctx;
	u->confirm_timeout_s = confirm_timeout_s;
	u->started_ns = loop->now();
	uds_init(&u->uds, port, loop);
	if (n_imgs == 0 || n_imgs > 2)
		return -EINVAL;

	/* Stage 1, before any traffic (GW-IMG-05). */
	u->state = UPD_VERIFY_LOCAL;
	for (unsigned int i = 0; i < n_imgs; i++) {
		struct img_summary s;

		if (imgverify_offline(imgs[i], lens[i], keys, &s) != 0) {
			u->sum = s;
			snprintf(u->why, sizeof(u->why), "image %u rejected: %s", i,
				 img_reason_name(s.reason));
			finish(u, UPD_REJECTED, UPD_RES_REJECTED);
			return 0;
		}
		u->cand[i] = imgs[i];
		u->cand_len[i] = lens[i];
		u->sum = s; /* keep the last summary for reporting */
	}
	go(u, UPD_READ_MODE);
	return 0;
}

void updater_on_event(struct updater *u, uint32_t events)
{
	uds_on_event(&u->uds, events);
}

void updater_abort(struct updater *u, const char *why)
{
	if (updater_active(u))
		abort_reset(u, why);
}

bool updater_active(const struct updater *u)
{
	return u->state != UPD_IDLE && u->state != UPD_DONE && u->state != UPD_FAILED &&
	       u->state != UPD_REJECTED;
}

const char *upd_state_name(enum upd_state s)
{
	static const char *const n[] = {
		"IDLE",		 "VERIFY_LOCAL", "READ_MODE", "READ_STATE",   "VERIFY_NODE",
		"SESSION",	 "READ_MODE2",	 "ERASE",     "DOWNLOAD_REQ", "TRANSFER",
		"TRANSFER_EXIT", "CHECK",	 "RESET",     "CONFIRM",      "DONE",
		"ABORT_RESET",	 "FAILED",	 "REJECTED",  "COMMIT",
	};

	return (unsigned int)s < sizeof(n) / sizeof(n[0]) ? n[s] : "?";
}

const char *upd_result_name(enum upd_result r)
{
	switch (r) {
	case UPD_RES_SUCCESS: return "success";
	case UPD_RES_ROLLED_BACK: return "rolled_back";
	case UPD_RES_FAILED: return "failed";
	case UPD_RES_REJECTED: return "rejected";
	default: return "none";
	}
}
