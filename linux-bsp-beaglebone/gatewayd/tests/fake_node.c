/* SPDX-License-Identifier: Apache-2.0 */
#include "fake_node.h"

#include <errno.h>
#include <string.h>

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static uint32_t crc32z(const uint8_t *p, size_t n)
{
	uint32_t c = 0xFFFFFFFFu;

	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
	}
	return ~c;
}

void fake_node_init(struct fake_node *fn, uint64_t (*now)(void))
{
	memset(fn, 0, sizeof(*fn));
	fn->now = now;
	fn->running_slot = 0;
	fn->version[0] = 0x01020000u;   /* 1.2.0 in slot A */
	fn->version[1] = 0xFFFFFFFFu;
	fn->version[2] = 0xFFFFFFFFu;
	fn->app_floor = 5;
	fn->max_block_len = 0x0802;
	fn->drop_block = -1;
	fn->session_lost_at_block = -1;
	fn->lost_running_slot = -1;
	fn->dl_format = 0x20;
	fn->polls_until_confirm = 2;
	fn->slot_state[0] = 0xA5;       /* slot A confirmed, B and golden empty */
	fn->slot_state[1] = 0xFF;
	fn->slot_state[2] = 0xFF;
	memset(fn->flash, 0xFF, sizeof(fn->flash));
}

unsigned int fake_node_count(const struct fake_node *fn, uint8_t sid)
{
	unsigned int n = 0;

	for (unsigned int i = 0; i < fn->n_log; i++)
		if (fn->log[i].n && fn->log[i].d[0] == sid)
			n++;
	return n;
}

static void reply_at(struct fake_node *fn, uint64_t at, const uint8_t *d, size_t n)
{
	if (fn->n_q < FN_MAX_Q) {
		memcpy(fn->q[fn->n_q].d, d, n);
		fn->q[fn->n_q].n = n;
		fn->q[fn->n_q].at_ns = at;
		fn->n_q++;
	}
}

static void reply(struct fake_node *fn, const uint8_t *d, size_t n)
{
	reply_at(fn, fn->now(), d, n);
}

static void fd00(struct fake_node *fn, uint8_t *r)
{
	memset(r, 0, 35);
	r[0] = 0x62;
	r[1] = 0xFD;
	r[2] = 0x00;
	r[3] = fn->mode;
	r[4] = fn->active_slot;
	r[5] = fn->running_slot;
	r[6] = fn->slot_state[0];
	r[7] = fn->slot_state[1];
	r[8] = fn->slot_state[2];
	put_be32(&r[11], fn->version[0]);
	put_be32(&r[15], fn->version[1]);
	put_be32(&r[19], fn->version[2]);
	put_be32(&r[23], fn->app_floor);
	r[27] = (uint8_t)(fn->serial_floor >> 8);
	r[28] = (uint8_t)fn->serial_floor;
	r[30] = fn->flags;
}

static void serve(struct fake_node *fn, const uint8_t *q, size_t n)
{
	uint8_t r[64];

	if (q[0] == 0x3E) {
		fn->tester_present++;
		return;   /* 3E 80: suppressed */
	}
	if (fn->silent || (fn->silent_after_reset && fn->reset_seen))
		return;
	if (fn->nrc_on_sid == q[0] && fn->nrc_times != 0) {
		if (fn->nrc_times > 0)
			fn->nrc_times--;
		r[0] = 0x7F;
		r[1] = q[0];
		r[2] = fn->nrc_value;
		reply(fn, r, 3);
		return;
	}
	if (fn->session_lost && (q[0] == 0x31 || q[0] == 0x34 || q[0] == 0x36 || q[0] == 0x37)) {
		r[0] = 0x7F; r[1] = q[0]; r[2] = 0x7F;   /* not in this (default) session */
		reply(fn, r, 3);
		return;
	}
	switch (q[0]) {
	case 0x22:
		if (n == 3 && q[1] == 0xFD && q[2] == 0x10 && fn->no_fd10) {
			r[0] = 0x7F; r[1] = 0x22; r[2] = 0x31;
			reply(fn, r, 3);
		} else if (n == 3 && q[1] == 0xFD && q[2] == 0x10) {
			r[0] = 0x62; r[1] = 0xFD; r[2] = 0x10; r[3] = fn->mode;
			reply(fn, r, 4);
		} else if (n == 3 && q[1] == 0xFD && q[2] == 0x00) {
			if (fn->reset_seen && fn->polls_until_confirm > 0)
				fn->polls_until_confirm--;
			if (fn->reset_seen && fn->polls_until_confirm == 0) {
				if (fn->roll_back) {
					fn->running_slot = fn->target ^ 1u;
					fn->slot_state[fn->target] = 0x00;   /* BAD */
					fn->flags &= (uint8_t)~0x20u;   /* trial over */
				} else {
					/* repo 2's bs_confirm_current() records a
					 * request; the bootloader commits at the next
					 * boot (FD00 shows TRIAL until then) */
					if (fn->self_commit) {
						fn->slot_state[fn->target] = 0xA5;
						fn->active_slot = fn->target;
						fn->flags &= (uint8_t)~0x20u;
					} else if (fn->slot_state[fn->target] == 0x3C) {
						/* only the trial image asks */
						fn->confirm_req = true;
						if (fn->fd00_confirm_bit)
							fn->flags |= 0x40u;
					}
				}
			}
			fd00(fn, r);
			reply(fn, r, fn->fd00_len ? fn->fd00_len : 35);
		} else {
			r[0] = 0x7F; r[1] = 0x22; r[2] = 0x31;
			reply(fn, r, 3);
		}
		break;
	case 0x10:
		if (q[1] == 0x02)
			fn->session_lost = false;
		if (fn->switch_to_bootloader && q[1] == 0x02)
			fn->mode = 2;
		r[0] = 0x50; r[1] = q[1]; r[2] = 0x00; r[3] = 0x32; r[4] = 0x01; r[5] = 0xF4;
		reply(fn, r, 6);
		break;
	case 0x31:
		if (q[2] == 0xFF && q[3] == 0x00) {
			uint64_t t = fn->now();

			fn->erases++;
			fn->written = 0;     /* the slot is erased: programming starts over */
			fn->n_bsc = 0;

			for (int i = 0; i < fn->erase_78_count; i++) {
				r[0] = 0x7F; r[1] = 0x31; r[2] = 0x78;
				reply_at(fn, t, r, 3);
				t += fn->erase_78_gap_ns;
			}
			r[0] = 0x71; r[1] = 0x01; r[2] = 0xFF; r[3] = 0x00; r[4] = fn->erase_status;
			reply_at(fn, t, r, 5);
		} else if (q[2] == 0xFF && q[3] == 0x01) {
			r[0] = 0x71; r[1] = 0x01; r[2] = 0xFF; r[3] = 0x01; r[4] = fn->check_status;
			reply(fn, r, 5);
		}
		break;
	case 0x34:
		r[0] = 0x74; r[1] = fn->dl_format;
		r[2] = (uint8_t)(fn->max_block_len >> 8);
		r[3] = (uint8_t)fn->max_block_len;
		reply(fn, r, 4);
		break;
	case 0x36:
		if (fn->session_lost_at_block >= 0 &&
		    fn->n_bsc == (unsigned int)fn->session_lost_at_block) {
			fn->session_lost_at_block = -1;   /* once */
			fn->session_lost = true;          /* the node reset: no reply */
			if (fn->lost_running_slot >= 0) {
				/* it came back in another state */
				fn->running_slot = (uint8_t)fn->lost_running_slot;
				fn->mode = fn->lost_mode;
				if (fn->running_slot < 3) {
					fn->slot_state[fn->running_slot] = 0xA5;
					fn->version[fn->running_slot] = 0x01020000u;
					fn->active_slot = fn->running_slot;
				}
			}
			return;
		}
		if (fn->n_bsc < sizeof(fn->bsc_seen))
			fn->bsc_seen[fn->n_bsc++] = q[1];
		if (fn->drop_block >= 0 && (unsigned int)fn->drop_block + 1u == fn->n_bsc) {
			/* the block is programmed but the reply is lost; the
			 * tester must resend it with the same counter */
			fn->drop_block = -1;
			memcpy(&fn->flash[fn->written], &q[2], n - 2);
			fn->written += (uint32_t)(n - 2);
			return;
		}
		r[0] = 0x76; r[1] = q[1];
		if (fn->wrong_bsc_times != 0) {
			if (fn->wrong_bsc_times > 0)
				fn->wrong_bsc_times--;
			r[1] = (uint8_t)(q[1] + 1u);   /* the counter of another block */
		}
		/* a repeated last block is acknowledged without reprogramming */
		if (fn->n_bsc >= 2 && fn->bsc_seen[fn->n_bsc - 2] == q[1]) {
			reply(fn, r, 2);
			break;
		}
		memcpy(&fn->flash[fn->written], &q[2], n - 2);
		fn->written += (uint32_t)(n - 2);
		reply(fn, r, 2);
		break;
	case 0x37:
		r[0] = 0x77;
		if (fn->reply_crc_on_exit) {
			put_be32(&r[1], crc32z(fn->flash, fn->written) ^ fn->crc_xor);
			reply(fn, r, 5);
		} else {
			reply(fn, r, 1);
		}
		break;
	case 0x11:
		r[0] = 0x51; r[1] = q[1];
		if (fn->reset_seen && fn->confirm_req && fn->commit_nrc_times != 0) {
			/* the trial image refuses the commit reset: no reset */
			if (fn->commit_nrc_times > 0)
				fn->commit_nrc_times--;
			r[0] = 0x7F; r[1] = 0x11; r[2] = fn->commit_nrc;
			reply(fn, r, 3);
			break;
		}
		if (fn->reset_seen && fn->confirm_req && fn->commit_drop)
			fn->commit_drop = false;   /* resets before the reply leaves */
		else
			reply(fn, r, 2);
		if (fn->reset_seen && fn->confirm_req) {
			/* the bootloader commits the requested confirmation */
			fn->commit_resets++;
			fn->confirm_req = false;
			fn->flags &= (uint8_t)~0x40u;
			fn->slot_state[fn->target] = 0xA5;
			fn->active_slot = fn->target;
			fn->flags &= (uint8_t)~0x20u;
			break;
		}
		fn->reset_seen = true;
		/* the inactive slot: B if A runs, otherwise A */
		fn->target = fn->running_slot == 0 ? 1u : 0u;
		if (fn->stay_on_old)
			break;
		if (fn->recovery_after_reset) {
			fn->mode = 1;
			fn->running_slot = 0xFF;
			fn->slot_state[fn->target] = 0x00;   /* BAD */
			break;
		}
		fn->running_slot = fn->target;
		fn->mode = 0;
		fn->flags |= 0x20u;   /* trial */
		fn->slot_state[fn->target] = 0x3C;   /* TRIAL */
		fn->version[fn->target] = 0x01030000u;
		break;
	default:
		r[0] = 0x7F; r[1] = q[0]; r[2] = 0x11;
		reply(fn, r, 3);
	}
}

static int f_open(struct isotp_port *p, const char *i, uint32_t t, uint32_t r, uint8_t pad)
{
	(void)p; (void)i; (void)t; (void)r; (void)pad;
	return 0;
}

static ssize_t f_send(struct isotp_port *p, const uint8_t *buf, size_t len)
{
	struct fake_node *fn = p->impl;

	if (fn->n_log < FN_MAX_LOG) {
		memcpy(fn->log[fn->n_log].d, buf, len);
		fn->log[fn->n_log].n = len;
		fn->log[fn->n_log].at_ns = fn->now();
		fn->n_log++;
	}
	serve(fn, buf, len);
	return (ssize_t)len;
}

static ssize_t f_recv(struct isotp_port *p, uint8_t *buf, size_t cap)
{
	struct fake_node *fn = p->impl;
	uint64_t now = fn->now();

	for (unsigned int i = 0; i < fn->n_q; i++) {
		if (fn->q[i].at_ns <= now) {
			size_t n = fn->q[i].n < cap ? fn->q[i].n : cap;

			memcpy(buf, fn->q[i].d, n);
			memmove(&fn->q[i], &fn->q[i + 1], (fn->n_q - i - 1) * sizeof(fn->q[0]));
			fn->n_q--;
			return (ssize_t)n;
		}
	}
	return 0;
}

static int f_fd(const struct isotp_port *p)
{
	(void)p;
	return -1;
}

static void f_close(struct isotp_port *p)
{
	(void)p;
}

const struct isotp_port_ops fake_isotp_ops = {
	.open = f_open, .send = f_send, .recv = f_recv, .fd = f_fd, .close = f_close,
};
