/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T-HOST-11 to T-HOST-17 and T-HOST-22: the UDS engine and the update
 * state machine against a scripted node, on a fake clock. Timings are the
 * real ones (P2 50 ms, P2* 5,000 ms, TesterPresent 2 s): the fake clock
 * jumps instead of the test waiting.
 */
#include <errno.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "fake_node.h"
#include "imgverify.h"
#include "store.h"
#include "unity.h"
#include "updater.h"

static uint64_t t_ns;
static uint64_t fake_now(void) { return t_ns; }

static struct loop L;
static struct fake_node FN;
static struct isotp_port P;
static struct keyset KS;
static struct updater U;
static int done_calls;
static uint8_t *img_a, *img_b, *img_bad;
static size_t len_a, len_b, len_bad;

static uint8_t *load(const char *name, size_t *len)
{
	char path[512];
	FILE *f;
	uint8_t *b;

	snprintf(path, sizeof(path), VECTORS "/images/%s", name);
	f = fopen(path, "rb");
	TEST_ASSERT_NOT_NULL_MESSAGE(f, path);
	b = malloc(512 * 1024);
	*len = fread(b, 1, 512 * 1024, f);
	fclose(f);
	return b;
}

static void on_done(void *ctx, struct updater *u)
{
	(void)ctx;
	(void)u;
	done_calls++;
}

/* Deliver due responses and timers, advancing the clock in small steps. */
static void run_for(uint64_t ns)
{
	uint64_t end = t_ns + ns;

	while (t_ns < end) {
		updater_on_event(&U, 1u /* EPOLLIN */);
		(void)loop_run_timers(&L);
		updater_on_event(&U, 1u);
		t_ns += 1000000;   /* 1 ms */
	}
}

static void run_until_done(uint64_t limit_ns)
{
	uint64_t end = t_ns + limit_ns;

	while (done_calls == 0 && t_ns < end)
		run_for(10000000);
}

void setUp(void)
{
	char hex[80];
	FILE *f = fopen(VECTORS "/images/root0.pub", "r");

	t_ns = 1000000000ull;
	TEST_ASSERT_EQUAL_INT(0, loop_init(&L, fake_now));
	fake_node_init(&FN, fake_now);
	memset(&P, 0, sizeof(P));
	P.ops = &fake_isotp_ops;
	P.impl = &FN;
	P.sock = -1;
	memset(&KS, 0, sizeof(KS));
	TEST_ASSERT_NOT_NULL(f);
	TEST_ASSERT_NOT_NULL(fgets(hex, sizeof(hex), f));
	fclose(f);
	TEST_ASSERT_EQUAL_INT(0, keyset_add_hex(&KS, 0, hex));
	KS.board_rev = 1;
	KS.flash_kb = 1024;
	done_calls = 0;
	img_a = load("v130-a.simg", &len_a);
	img_b = load("v130-b.simg", &len_b);
	img_bad = NULL;
}

void tearDown(void)
{
	loop_close(&L);
	free(img_a);
	free(img_b);
	free(img_bad);
}

static uint32_t fn_status_count;

static bool fn_confirm_requested(void *ctx, uint8_t node, uint32_t since)
{
	(void)ctx;
	(void)node;
	if (FN.confirm_req)
		fn_status_count++;   /* a fresh NODE_STATUS with the request */
	return FN.confirm_req && fn_status_count != since;
}

static uint32_t fn_status_mark(void *ctx, uint8_t node)
{
	(void)ctx;
	(void)node;
	return fn_status_count;
}

static void start_both(void)
{
	const uint8_t *imgs[2] = { img_a, img_b };
	size_t lens[2] = { len_a, len_b };

	TEST_ASSERT_EQUAL_INT(0, updater_start(&U, 1, &L, &P, &KS, imgs, lens, 2, 150, on_done,
					       NULL));
	U.confirm_requested = fn_confirm_requested;
	U.status_mark = fn_status_mark;
}

/* T-HOST-11: the happy path, request by request */
static void test_happy_path(void)
{
	static const uint8_t want_first[][4] = {
		{ 0x22, 0xFD, 0x10 }, { 0x22, 0xFD, 0x00 }, { 0x10, 0x02 },
		{ 0x22, 0xFD, 0x10 }, { 0x31, 0x01, 0xFF, 0x00 }, { 0x34, 0x00, 0x44 },
	};

	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_INT(1, done_calls);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	for (unsigned int i = 0; i < 6; i++)
		TEST_ASSERT_EQUAL_HEX8_ARRAY(want_first[i], FN.log[i].d,
					     want_first[i][0] == 0x10 ? 2 : (i == 4 ? 4 : 3));
	/* the node runs slot A, so the slot B build is the one sent */
	TEST_ASSERT_EQUAL_UINT8(1, U.target_slot);
	TEST_ASSERT_EQUAL_UINT32(U.sum.image_len, FN.written);
	TEST_ASSERT_EQUAL_MEMORY(img_b, FN.flash, U.sum.image_len);
	/* 0x34 carries the slot B base (the image starts with its header) */
	TEST_ASSERT_EQUAL_HEX8_ARRAY(((uint8_t[]){ 0x08, 0x08, 0x00, 0x00 }), &FN.log[5].d[3], 4);
	TEST_ASSERT_EQUAL_UINT(1, fake_node_count(&FN, 0x37));
	TEST_ASSERT_EQUAL_UINT(2, fake_node_count(&FN, 0x31));   /* erase, check */
	TEST_ASSERT_EQUAL_UINT(2, fake_node_count(&FN, 0x11));   /* into trial, commit */
	/* repo 3's application form: erase without address and size */
	TEST_ASSERT_EQUAL_size_t(4, FN.log[4].n);
}

/* repo 2's bootloader form when the node is the bootloader after 10 02 */
static void test_bootloader_server_erase_form(void)
{
	FN.switch_to_bootloader = true;
	FN.reply_crc_on_exit = true;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_TRUE(U.bootloader_server);
	TEST_ASSERT_EQUAL_size_t(13, FN.log[4].n);
	TEST_ASSERT_EQUAL_HEX8(0x44, FN.log[4].d[4]);
	TEST_ASSERT_EQUAL_HEX8_ARRAY(((uint8_t[]){ 0x08, 0x08, 0x00, 0x00, 0x00, 0x06, 0x00,
						    0x00 }), &FN.log[4].d[5], 8);
}

/* M13e: repo 2's confirm is a request; the tester resets once more and the
 * bootloader commits (CONFIRMED and active, contract section 5 steps 13 to 15) */
static void test_commit_reset_after_confirm_request(void)
{
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(1, FN.commit_resets);
	TEST_ASSERT_EQUAL_UINT(2, fake_node_count(&FN, 0x11));
	TEST_ASSERT_EQUAL_HEX8(0xA5, FN.slot_state[1]);
	TEST_ASSERT_EQUAL_UINT8(1, FN.active_slot);
}

/* uds_p2_min_ms: a floor under the node's announced P2 (emulated nodes) */
static void test_p2_floor(void)
{
	struct uds_client c;
	static const uint8_t r50[] = { 0x50, 0x02, 0x00, 0x32, 0x01, 0xF4 };

	uds_set_p2_floor(0);
	uds_init(&c, &P, &L);
	uds_apply_session_timing(&c, r50, sizeof(r50));
	TEST_ASSERT_EQUAL_UINT32(50, c.p2_ms);
	TEST_ASSERT_EQUAL_UINT32(5000, c.p2star_ms);
	uds_set_p2_floor(2000);
	uds_init(&c, &P, &L);
	TEST_ASSERT_EQUAL_UINT32(2000, c.p2_ms);
	uds_apply_session_timing(&c, r50, sizeof(r50));
	TEST_ASSERT_EQUAL_UINT32(2000, c.p2_ms);
	TEST_ASSERT_EQUAL_UINT32(5000, c.p2star_ms);
	/* a floor above the announced P2* raises P2* too (header contract) */
	uds_set_p2_floor(6000);
	uds_init(&c, &P, &L);
	uds_apply_session_timing(&c, r50, sizeof(r50));
	TEST_ASSERT_EQUAL_UINT32(6000, c.p2_ms);
	TEST_ASSERT_EQUAL_UINT32(6000, c.p2star_ms);
	uds_set_p2_floor(0);
}

/* M13e: the node resets mid-download; the retried block meets NRC 0x7F, and
 * the tester sends 10 02 and starts over at the erase */
static void test_session_lost_restarts_at_erase(void)
{
	FN.session_lost_at_block = 1;   /* the second block: the test images are small */
	start_both();
	run_until_done(400ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_INT(1, U.restarts);
	TEST_ASSERT_EQUAL_UINT(2, FN.erases);
	TEST_ASSERT_EQUAL_UINT32(U.sum.image_len, FN.written);
	TEST_ASSERT_EQUAL_MEMORY(img_b, FN.flash, U.sum.image_len);
}

/* the request with SID sid, the k-th one (0-based), or NULL */
static const struct fn_pdu *nth_req(uint8_t sid, unsigned int k)
{
	for (unsigned int i = 0; i < FN.n_log; i++)
		if (FN.log[i].n && FN.log[i].d[0] == sid && k-- == 0)
			return &FN.log[i];
	return NULL;
}

/* the node lost the session and came back running slot B (another reset
 * took it there): the restart reads 0xFD00 again and sends the slot A build
 * to slot A, instead of carrying on into the slot it now runs */
static void test_session_lost_retargets_other_slot(void)
{
	const struct fn_pdu *dl;

	FN.session_lost_at_block = 1;
	FN.lost_running_slot = 1;
	FN.lost_mode = 0;
	start_both();
	run_until_done(400ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_INT(1, U.restarts);
	/* the restart reads 0xFD10 and 0xFD00 again before its 10 02 */
	TEST_ASSERT_EQUAL_HEX8(0x10, nth_req(0x22, 3)->d[2]);
	TEST_ASSERT_EQUAL_HEX8(0x00, nth_req(0x22, 4)->d[2]);
	TEST_ASSERT_TRUE(nth_req(0x22, 4) < nth_req(0x10, 1));
	dl = nth_req(0x34, 0);
	TEST_ASSERT_EQUAL_HEX8_ARRAY(((uint8_t[]){ 0x08, 0x08, 0x00, 0x00 }), &dl->d[3], 4);
	dl = nth_req(0x34, 1);
	TEST_ASSERT_NOT_NULL(dl);
	TEST_ASSERT_EQUAL_HEX8_ARRAY(((uint8_t[]){ 0x08, 0x02, 0x00, 0x00 }), &dl->d[3], 4);
	TEST_ASSERT_EQUAL_UINT8(0, U.target_slot);
	TEST_ASSERT_EQUAL_UINT8(1, U.before.running_slot);
	TEST_ASSERT_EQUAL_MEMORY(img_a, FN.flash, U.sum.image_len);
	TEST_ASSERT_EQUAL_UINT8(0, FN.active_slot);
}

/* the node came back in the bootloader's recovery (golden running, mode
 * 1): re-targeted to slot A, with the bootloader's erase form */
static void test_session_lost_retargets_recovery(void)
{
	const struct fn_pdu *er;

	FN.session_lost_at_block = 1;
	FN.lost_running_slot = 2;
	FN.lost_mode = 1;
	start_both();
	run_until_done(400ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT8(0, U.target_slot);
	TEST_ASSERT_TRUE(U.bootloader_server);
	er = nth_req(0x31, 1); /* the second erase */
	TEST_ASSERT_NOT_NULL(er);
	TEST_ASSERT_EQUAL_size_t(13, er->n);
	TEST_ASSERT_EQUAL_HEX8_ARRAY(((uint8_t[]){ 0x08, 0x02, 0x00, 0x00 }), &er->d[5], 4);
	TEST_ASSERT_EQUAL_MEMORY(img_a, FN.flash, U.sum.image_len);
}

/* a node that keeps losing the session: give up after UPD_MAX_RESTARTS */
static void test_session_lost_too_often_fails(void)
{
	FN.nrc_on_sid = 0x36;
	FN.nrc_value = 0x7F;
	FN.nrc_times = -1;
	start_both();
	run_until_done(400ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("failed", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_INT(UPD_MAX_RESTARTS, U.restarts);
	TEST_ASSERT_EQUAL_UINT(UPD_MAX_RESTARTS + 1u, FN.erases);
}

/* NODE_STATUS bits from before the trial reset are not the trial image's
 * request: no commit until a newer frame says so */
static bool stale_confirm(void *ctx, uint8_t node, uint32_t since)
{
	(void)ctx;
	(void)node;
	return since != 41u;   /* the status count never moves past the mark */
}

static uint32_t stale_mark(void *ctx, uint8_t node)
{
	(void)ctx;
	(void)node;
	return 41u;
}

static void test_stale_confirm_bits_ignored(void)
{
	FN.polls_until_confirm = 1000000;   /* the node never asks */
	start_both();
	U.confirm_requested = stale_confirm;
	U.status_mark = stale_mark;
	run_until_done(400ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("failed", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(0, FN.commit_resets);
	TEST_ASSERT_EQUAL_UINT(1, fake_node_count(&FN, 0x11));
}

/* repo 2 v0.2.1: the request shows in 0xFD00 byte 27 bit 6, with no
 * NODE_STATUS hook at all */
static void test_commit_on_fd00_confirm_bit(void)
{
	FN.fd00_confirm_bit = true;
	start_both();
	U.confirm_requested = NULL;
	U.status_mark = NULL;
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(1, FN.commit_resets);
	TEST_ASSERT_EQUAL_HEX8(0x00, FN.flags & 0x40u);   /* cleared by the commit */
}

/* a node that commits by itself needs no second reset */
static void test_self_committing_node(void)
{
	FN.self_commit = true;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(0, FN.commit_resets);
	TEST_ASSERT_EQUAL_UINT(1, fake_node_count(&FN, 0x11));
}

/* without the confirm request the slot is never committed: no success */
static void test_no_confirm_request_no_success(void)
{
	U.confirm_requested = NULL;
	FN.polls_until_confirm = 1000000;
	start_both();
	U.confirm_requested = NULL;
	run_until_done(400ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("failed", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(1, fake_node_count(&FN, 0x11));
}

/* M13e: repo 3's application answers NRC 0x31 to 0xFD10; the mode comes
 * from 0xFD00 and the application's erase form is used */
static void test_application_without_fd10(void)
{
	FN.no_fd10 = true;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_FALSE(U.bootloader_server);
	TEST_ASSERT_EQUAL_size_t(4, FN.log[4].n);      /* 31 01 FF 00, no arguments */
}

/* T-HOST-12: NRC 0x78 extends the wait to P2* each time */
static void test_response_pending_extends(void)
{
	FN.erase_78_count = 4;
	FN.erase_78_gap_ns = 4500ull * 1000000ull;   /* under P2* = 5 s */
	start_both();
	run_until_done(300ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT32(4, U.uds.st.pending_78);
	TEST_ASSERT_EQUAL_UINT(1, fake_node_count(&FN, 0x31) - 1);   /* erase sent once */
}

/* T-HOST-12: a gap longer than P2* after a 0x78 is a timeout */
static void test_pending_gap_over_p2star_times_out(void)
{
	FN.erase_78_count = 1;
	FN.erase_78_gap_ns = 5200ull * 1000000ull;
	start_both();
	run_for(5100ull * 1000000ull + 200000000ull);
	TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1, U.uds.st.timeouts);
	TEST_ASSERT_GREATER_OR_EQUAL_UINT(2, fake_node_count(&FN, 0x31));   /* retried */
}

/* T-HOST-12: P2 is the node's 50 ms; silence means retries, then abort */
static void test_silent_node_retries_then_resets(void)
{
	FN.silent = true;
	start_both();
	run_until_done(5ull * 1000000000ull);
	TEST_ASSERT_EQUAL_INT(1, done_calls);
	TEST_ASSERT_EQUAL_STRING("failed", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(1 + UPD_MAX_RETRIES, fake_node_count(&FN, 0x22));
	/* T-HOST-17: the abort path always sends 11 01 */
	TEST_ASSERT_EQUAL_UINT(1, fake_node_count(&FN, 0x11));
	TEST_ASSERT_EQUAL_HEX8(0x01, FN.log[FN.n_log - 1].d[1]);
	/* first retry about 50 ms after the request (P2) */
	TEST_ASSERT_UINT64_WITHIN(5000000, 50000000, FN.log[1].at_ns - FN.log[0].at_ns);
}

/* T-HOST-13: TesterPresent every 2 s in a non-default session, not while busy */
static void test_tester_present_cadence(void)
{
	struct uds_client c;
	static const uint8_t req[3] = { 0x22, 0xFD, 0x00 };

	uds_set_p2_floor(5000);	/* so the request below is awaited for 5 s */
	uds_init(&c, &P, &L);
	uds_set_session_active(&c, true);
	run_for(6100ull * 1000000ull);
	TEST_ASSERT_EQUAL_UINT(3, FN.tester_present);
	FN.silent = true;
	TEST_ASSERT_EQUAL_INT(0, uds_request(&c, req, 3, NULL, NULL));
	/* M13e: waiting for a response does not keep the server's S3 alive;
	 * 3E 80 goes on every 2 s */
	run_for(4100ull * 1000000ull);
	TEST_ASSERT_TRUE(c.busy);
	TEST_ASSERT_EQUAL_UINT(5, FN.tester_present);
	uds_set_p2_floor(0);
	uds_set_session_active(&c, false);
	uds_stop(&c);
	run_for(4100ull * 1000000ull);
	TEST_ASSERT_EQUAL_UINT(5, FN.tester_present);	/* none after the session ends */
}

/* T-HOST-14: block length from maxNumberOfBlockLength, capped at 4093 */
static void test_block_sizing(void)
{
	FN.max_block_len = 0x1000;   /* would be 4094 data bytes */
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT32(UPD_MAX_BLOCK, U.block_len);
	tearDown();
	setUp();
	FN.max_block_len = 0x0802;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_UINT32(2048, U.block_len);
	TEST_ASSERT_EQUAL_UINT32((U.sum.image_len + 2047) / 2048, U.blocks_total);
}

/* T-HOST-15: bsc runs 01..FF, 00, 01 ...; a lost reply resends the same bsc */
static void test_bsc_wrap_and_resend(void)
{
	FN.max_block_len = 18;   /* 16 data bytes: 4868 / 16 = 305 blocks */
	FN.drop_block = 10;
	start_both();
	run_until_done(400ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_HEX8(0x01, FN.bsc_seen[0]);
	TEST_ASSERT_EQUAL_HEX8(FN.bsc_seen[10], FN.bsc_seen[11]);   /* resent */
	/* after the resend, 0xFF is followed by 0x00 */
	for (unsigned int i = 12; i + 1 < FN.n_bsc; i++)
		TEST_ASSERT_EQUAL_HEX8((uint8_t)(FN.bsc_seen[i] + 1), FN.bsc_seen[i + 1]);
	TEST_ASSERT_GREATER_THAN(256, FN.n_bsc);
	TEST_ASSERT_EQUAL_MEMORY(img_b, FN.flash, U.sum.image_len);
}

/* T-HOST-16: the NRC table */
static void test_nrc_table(void)
{
	static const uint8_t abort_nrcs[] = { 0x10, 0x11, 0x12, 0x13, 0x22, 0x24, 0x31, 0x33,
					      0x70, 0x71, 0x72, 0x73, 0x7E, 0x7F, 0x93 };

	for (unsigned int i = 0; i < sizeof(abort_nrcs); i++)
		TEST_ASSERT_EQUAL_INT(NRC_ABORT, upd_nrc_action(abort_nrcs[i]));
	TEST_ASSERT_EQUAL_INT(NRC_RETRY_BUSY, upd_nrc_action(0x21));
	TEST_ASSERT_EQUAL_INT(NRC_WAIT, upd_nrc_action(0x78));
}

/* T-HOST-16: 0x21 busy is retried after 100 ms */
static void test_busy_retried(void)
{
	FN.nrc_on_sid = 0x34;
	FN.nrc_value = 0x21;
	FN.nrc_times = 2;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(3, fake_node_count(&FN, 0x34));
}

/* T-HOST-16/17: 0x73 aborts, records the NRC and resets the node */
static void test_wrong_bsc_aborts(void)
{
	FN.nrc_on_sid = 0x36;
	FN.nrc_value = 0x73;
	FN.nrc_times = -1;
	start_both();
	run_until_done(60ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("failed", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_HEX8(0x73, U.last_nrc);
	TEST_ASSERT_EQUAL_HEX8(0x11, FN.log[FN.n_log - 1].d[0]);
}

/* the node's own check fails: abort and reset */
static void test_check_routine_failure(void)
{
	FN.check_status = 0x01;
	start_both();
	run_until_done(60ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("failed", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_HEX8(0x01, U.check_status);
}

/* The abort path: result failed with the reason, and the last request the
 * node saw is the abort's 11 01. */
static void assert_aborted(const char *why)
{
	TEST_ASSERT_EQUAL_INT(1, done_calls);
	TEST_ASSERT_EQUAL_STRING("failed", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_STRING(why, U.why);
	TEST_ASSERT_EQUAL_HEX8(0x11, FN.log[FN.n_log - 1].d[0]);
	TEST_ASSERT_EQUAL_HEX8(0x01, FN.log[FN.n_log - 1].d[1]);
}

/* 0xFD00 with fewer than 32 data bytes: abort before any session change */
static void test_malformed_fd00_aborts(void)
{
	FN.fd00_len = 3 + 20;
	start_both();
	run_until_done(10ull * 1000000000ull);
	assert_aborted("malformed DID 0xFD00");
	TEST_ASSERT_EQUAL_UINT(0, fake_node_count(&FN, 0x10));
	TEST_ASSERT_EQUAL_UINT(1, fake_node_count(&FN, 0x11));
}

/* a node in the bootloader's recovery (mode 1, running slot none) is
 * updated into slot A with the bootloader's erase form */
static void test_node_in_recovery_updated_into_slot_a(void)
{
	FN.mode = 1;
	FN.running_slot = 0xFF;
	FN.slot_state[0] = 0x00; /* BAD */
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT8(0xFF, U.before.running_slot);
	TEST_ASSERT_EQUAL_UINT8(1, U.before.mode);
	TEST_ASSERT_EQUAL_UINT8(0, U.target_slot);
	TEST_ASSERT_TRUE(U.bootloader_server);
	TEST_ASSERT_EQUAL_size_t(13, FN.log[4].n);
	TEST_ASSERT_EQUAL_HEX8_ARRAY(((uint8_t[]){ 0x08, 0x02, 0x00, 0x00 }), &FN.log[4].d[5], 4);
	TEST_ASSERT_EQUAL_MEMORY(img_a, FN.flash, U.sum.image_len);
}

/* the erase routine answers with a non-zero status: no download */
static void test_erase_status_failure_aborts(void)
{
	FN.erase_status = 0x02;
	start_both();
	run_until_done(60ull * 1000000000ull);
	assert_aborted("erase routine reported failure");
	TEST_ASSERT_EQUAL_UINT(0, fake_node_count(&FN, 0x34));
}

/* a 74 whose lengthFormatIdentifier has no length bytes, or more than
 * four: no transfer */
static void test_malformed_74_aborts(void)
{
	FN.dl_format = 0x00;
	start_both();
	run_until_done(60ull * 1000000000ull);
	assert_aborted("malformed 0x74 response");
	TEST_ASSERT_EQUAL_UINT(0, fake_node_count(&FN, 0x36));
	tearDown();
	setUp();
	FN.dl_format = 0x50; /* five length bytes */
	start_both();
	run_until_done(60ull * 1000000000ull);
	assert_aborted("malformed 0x74 response");
	TEST_ASSERT_EQUAL_UINT(0, fake_node_count(&FN, 0x36));
}

/* repo 2's 77 <crc32> differs from the CRC-32 of the sent bytes: no check
 * routine, abort */
static void test_crc_mismatch_on_exit_aborts(void)
{
	FN.switch_to_bootloader = true;
	FN.reply_crc_on_exit = true;
	FN.crc_xor = 0x00000100u;
	start_both();
	run_until_done(60ull * 1000000000ull);
	assert_aborted("CRC-32 of the received image differs");
	TEST_ASSERT_EQUAL_UINT(1, fake_node_count(&FN, 0x37));
	TEST_ASSERT_EQUAL_UINT(1, fake_node_count(&FN, 0x31)); /* the erase only */
}

/* 76 echoing another block's counter: the block is resent with the same
 * bsc; after UPD_MAX_RETRIES mismatches the update aborts */
static void test_bsc_mismatch_resends_then_aborts(void)
{
	FN.wrong_bsc_times = 1;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_HEX8(0x01, FN.bsc_seen[0]);
	TEST_ASSERT_EQUAL_HEX8(0x01, FN.bsc_seen[1]); /* resent, same bsc */
	TEST_ASSERT_EQUAL_MEMORY(img_b, FN.flash, U.sum.image_len);
	tearDown();
	setUp();
	FN.wrong_bsc_times = -1;
	start_both();
	run_until_done(60ull * 1000000000ull);
	assert_aborted("block sequence counter mismatch");
	TEST_ASSERT_EQUAL_UINT(1 + UPD_MAX_RETRIES, fake_node_count(&FN, 0x36));
	for (unsigned int i = 0; i < FN.n_bsc; i++)
		TEST_ASSERT_EQUAL_HEX8(0x01, FN.bsc_seen[i]);
}

/* the node commits but its reply to the commit reset is lost: success at
 * the next poll, no further 11 01 */
static void test_commit_reply_lost(void)
{
	FN.commit_drop = true;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(1, FN.commit_resets);
	TEST_ASSERT_EQUAL_UINT(2, fake_node_count(&FN, 0x11));
	TEST_ASSERT_FALSE(FN.commit_drop); /* the knob was used */
}

/* the trial image refuses the commit reset (NRC 0x22): asked again at the
 * next poll; refused every time, the window ends as failed with the NRC */
static void test_commit_reset_refused(void)
{
	FN.commit_nrc = 0x22;
	FN.commit_nrc_times = 1;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("success", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_INT(1, U.commit_refusals);
	TEST_ASSERT_EQUAL_UINT(1, FN.commit_resets);
	TEST_ASSERT_EQUAL_UINT(3, fake_node_count(&FN, 0x11));
	tearDown();
	setUp();
	FN.commit_nrc = 0x22;
	FN.commit_nrc_times = -1;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("failed", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_INT(1 + UPD_MAX_RETRIES, U.commit_refusals);
	TEST_ASSERT_EQUAL_UINT(0, FN.commit_resets);
	TEST_ASSERT_EQUAL_UINT(2 + UPD_MAX_RETRIES, fake_node_count(&FN, 0x11));
	TEST_ASSERT_EQUAL_HEX8(0x22, U.last_nrc);
	TEST_ASSERT_EQUAL_STRING("no confirmation in 150 s: the commit reset was refused 4 times, "
				 "NRC 0x22",
				 U.why);
}

/* updater_abort() mid-transfer (gwctl or shutdown): the outstanding
 * request is dropped (not retried), 11 01 is sent, the result is failed
 * with the given reason. Once finished, a second abort does nothing. */
static void test_updater_abort(void)
{
	unsigned int resets;

	FN.drop_block = 1; /* block 2's reply is lost: the request stays open */
	start_both();
	while (fake_node_count(&FN, 0x36) < 2)
		run_for(1000000);
	TEST_ASSERT_TRUE(updater_active(&U));
	TEST_ASSERT_EQUAL_INT(UPD_TRANSFER, U.state);
	TEST_ASSERT_TRUE(U.uds.busy);
	updater_abort(&U, "aborted by operator");
	TEST_ASSERT_EQUAL_INT(UPD_ABORT_RESET, U.state);
	run_until_done(10ull * 1000000000ull);
	assert_aborted("aborted by operator");
	TEST_ASSERT_FALSE(updater_active(&U));
	resets = fake_node_count(&FN, 0x11);
	TEST_ASSERT_EQUAL_UINT(1, resets);
	TEST_ASSERT_EQUAL_UINT(2, fake_node_count(&FN, 0x36)); /* block 2 not resent */
	updater_abort(&U, "again");
	run_for(1000000000ull);
	TEST_ASSERT_EQUAL_INT(1, done_calls);
	TEST_ASSERT_EQUAL_UINT(resets, fake_node_count(&FN, 0x11));
	TEST_ASSERT_EQUAL_STRING("aborted by operator", U.why);
}

/* the new image fails its trial: rolled_back */
static void test_rollback_detected(void)
{
	FN.roll_back = true;
	FN.polls_until_confirm = 3;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("rolled_back", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_STRING("node rolled back, reason 0x00", U.why);
}

/* the node answers on its old slot in application mode all through the
 * window: it never left it, which is a rollback */
static void test_never_left_old_slot_is_rollback(void)
{
	FN.stay_on_old = true;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("rolled_back", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_STRING("node still runs the old slot after the confirm window", U.why);
}

/* a node that never answers after the reset has not rolled back: failed,
 * and the reason says it was silent */
static void test_silent_after_reset_is_failed(void)
{
	FN.silent_after_reset = true;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_INT(1, done_calls);
	TEST_ASSERT_EQUAL_STRING("failed", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_STRING("no answer from the node in 150 s after the reset", U.why);
	TEST_ASSERT_EQUAL_UINT32(0, U.confirm_replies);
}

/* a node that comes back in bootloader recovery (0xFD00 mode 1, running
 * slot none) has not rolled back either: failed, recovery named */
static void test_recovery_after_reset_is_failed(void)
{
	FN.recovery_after_reset = true;
	start_both();
	run_until_done(200ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("failed", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_STRING("node in bootloader mode 1 (running slot 0xFF) after the confirm "
				 "window",
				 U.why);
	TEST_ASSERT_FALSE(U.seen_old_slot);
}

/* T-HOST-22: a rejected image produces zero sends */
static void test_tampered_image_no_traffic(void)
{
	const uint8_t *imgs[1];
	size_t lens[1];

	img_bad = load("tampered-a.simg", &len_bad);
	imgs[0] = img_bad;
	lens[0] = len_bad;
	TEST_ASSERT_EQUAL_INT(0, updater_start(&U, 1, &L, &P, &KS, imgs, lens, 1, 150, on_done,
					       NULL));
	TEST_ASSERT_EQUAL_INT(1, done_calls);
	TEST_ASSERT_EQUAL_STRING("rejected", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(0, FN.n_log);
}

/* Stage 1 rejections reach the updates table: main.c's upd_done() stores
 * a finished "rejected" row with the reason when updater_start() rejects
 * before start_update() has opened one. This done callback does the same. */
static struct store ST;

static void store_done(void *ctx, struct updater *u)
{
	(void)ctx;
	done_calls++;
	if (u->result == UPD_RES_REJECTED)
		TEST_ASSERT_GREATER_THAN_INT64(0, store_update_rejected(&ST, u->node, "00", "1.3.0",
									 u->sum.sec_counter, u->why,
									 42));
}

static void test_stage1_rejection_stored(void)
{
	const uint8_t *imgs[1];
	size_t lens[1];
	sqlite3_stmt *q;

	TEST_ASSERT_EQUAL_INT(0, store_open(&ST, ":memory:", 16, 0, 0));
	img_bad = load("tampered-a.simg", &len_bad);
	imgs[0] = img_bad;
	lens[0] = len_bad;
	TEST_ASSERT_EQUAL_INT(0, updater_start(&U, 3, &L, &P, &KS, imgs, lens, 1, 150, store_done,
					       NULL));
	TEST_ASSERT_EQUAL_INT(1, done_calls);
	TEST_ASSERT_EQUAL_UINT(0, FN.n_log);
	TEST_ASSERT_EQUAL_INT(SQLITE_OK,
			      sqlite3_prepare_v2(ST.db,
						 "SELECT node_id, result, reason, started_ns, "
						 "finished_ns FROM updates",
						 -1, &q, NULL));
	TEST_ASSERT_EQUAL_INT(SQLITE_ROW, sqlite3_step(q));
	TEST_ASSERT_EQUAL_INT(3, sqlite3_column_int(q, 0));
	TEST_ASSERT_EQUAL_STRING("rejected", (const char *)sqlite3_column_text(q, 1));
	TEST_ASSERT_EQUAL_STRING(U.why, (const char *)sqlite3_column_text(q, 2));
	TEST_ASSERT_EQUAL_STRING_LEN("image 0 rejected: ", (const char *)sqlite3_column_text(q, 2),
				     18);
	TEST_ASSERT_EQUAL_INT64(42, sqlite3_column_int64(q, 3));
	TEST_ASSERT_EQUAL_INT64(42, sqlite3_column_int64(q, 4));
	TEST_ASSERT_EQUAL_INT(SQLITE_DONE, sqlite3_step(q));
	sqlite3_finalize(q);
	/* not "running": a gateway restart does not take it for an interrupted one */
	{
		uint32_t mask;

		TEST_ASSERT_EQUAL_INT(0, store_update_mark_interrupted(&ST, 50, &mask));
	}
	store_close(&ST);
}

/* schema 1 to 2: a store written before updates.reason keeps its rows */
static void test_store_schema_v1_migrates(void)
{
	char path[] = "/tmp/gw-upd-schemaXXXXXX";
	int fd = mkstemp(path);
	sqlite3 *db;
	sqlite3_stmt *q;

	TEST_ASSERT_GREATER_OR_EQUAL_INT(0, fd);
	close(fd);
	TEST_ASSERT_EQUAL_INT(SQLITE_OK, sqlite3_open(path, &db));
	TEST_ASSERT_EQUAL_INT(SQLITE_OK,
			      sqlite3_exec(db,
					   "CREATE TABLE updates (id INTEGER PRIMARY KEY, node_id "
					   "INTEGER, image_sha256 TEXT, version TEXT, sec_counter "
					   "INTEGER, started_ns INTEGER, finished_ns INTEGER, result "
					   "TEXT, nrc INTEGER);"
					   "INSERT INTO updates(node_id,result) VALUES(4,'success');"
					   "PRAGMA user_version = 1;",
					   NULL, NULL, NULL));
	sqlite3_close(db);
	TEST_ASSERT_EQUAL_INT(0, store_open(&ST, path, 16, 0, 0));
	TEST_ASSERT_GREATER_THAN_INT64(0, store_update_rejected(&ST, 5, "ab", "1.3.0", 6,
								 "image 0 rejected: x", 7));
	TEST_ASSERT_EQUAL_INT(SQLITE_OK,
			      sqlite3_prepare_v2(ST.db,
						 "SELECT node_id, result, reason FROM updates "
						 "ORDER BY id",
						 -1, &q, NULL));
	TEST_ASSERT_EQUAL_INT(SQLITE_ROW, sqlite3_step(q));
	TEST_ASSERT_EQUAL_INT(4, sqlite3_column_int(q, 0));
	TEST_ASSERT_EQUAL_STRING("success", (const char *)sqlite3_column_text(q, 1));
	TEST_ASSERT_EQUAL_INT(SQLITE_NULL, sqlite3_column_type(q, 2));
	TEST_ASSERT_EQUAL_INT(SQLITE_ROW, sqlite3_step(q));
	TEST_ASSERT_EQUAL_STRING("image 0 rejected: x", (const char *)sqlite3_column_text(q, 2));
	sqlite3_finalize(q);
	TEST_ASSERT_EQUAL_INT(SQLITE_OK,
			      sqlite3_prepare_v2(ST.db, "PRAGMA user_version", -1, &q, NULL));
	TEST_ASSERT_EQUAL_INT(SQLITE_ROW, sqlite3_step(q));
	TEST_ASSERT_EQUAL_INT(STORE_SCHEMA_VERSION, sqlite3_column_int(q, 0));
	TEST_ASSERT_EQUAL_INT(2, STORE_SCHEMA_VERSION);
	sqlite3_finalize(q);
	store_close(&ST);
	(void)unlink(path);
	{
		char side[64];

		snprintf(side, sizeof(side), "%s-wal", path);
		(void)unlink(side);
		snprintf(side, sizeof(side), "%s-shm", path);
		(void)unlink(side);
	}
}

static void test_unknown_key_no_traffic(void)
{
	const uint8_t *imgs[1];
	size_t lens[1];

	img_bad = load("unknown-key-a.simg", &len_bad);
	imgs[0] = img_bad;
	lens[0] = len_bad;
	(void)updater_start(&U, 1, &L, &P, &KS, imgs, lens, 1, 150, on_done, NULL);
	TEST_ASSERT_EQUAL_STRING("rejected", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(0, FN.n_log);
}

/* GW-IMG-03: below the node's floor, rejected before any session change */
static void test_low_counter_rejected_without_session(void)
{
	const uint8_t *imgs[1];
	size_t lens[1];

	FN.running_slot = 1;   /* slot A is the inactive one */
	img_bad = load("low-counter-a.simg", &len_bad);
	imgs[0] = img_bad;
	lens[0] = len_bad;
	(void)updater_start(&U, 1, &L, &P, &KS, imgs, lens, 1, 150, on_done, NULL);
	run_until_done(5ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("rejected", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(0, fake_node_count(&FN, 0x10));
	TEST_ASSERT_EQUAL_UINT(2, fake_node_count(&FN, 0x22));
}

/* only the slot A build given, but the node runs A: wrong build, no session */
static void test_wrong_slot_build_rejected(void)
{
	const uint8_t *imgs[1] = { img_a };
	size_t lens[1] = { len_a };

	(void)updater_start(&U, 1, &L, &P, &KS, imgs, lens, 1, 150, on_done, NULL);
	run_until_done(5ull * 1000000000ull);
	TEST_ASSERT_EQUAL_STRING("rejected", upd_result_name(U.result));
	TEST_ASSERT_EQUAL_UINT(0, fake_node_count(&FN, 0x10));
}

/*
 * A scripted ISO-TP port for direct uds_client tests (bug B, chapter 27
 * section 27.15). send() can be told to fail once with -EAGAIN; recv()
 * returns queued raw PDUs in order, or a one-shot error.
 */
struct scriptport {
	uint8_t q[16][64];
	size_t ql[16];
	unsigned int nq, head;
	unsigned int sends;
	int eagain_once;
	int recv_err; /* one-shot negative errno from recv() */
};

static int sp_open(struct isotp_port *p, const char *i, uint32_t tx, uint32_t rx, uint8_t pad)
{
	(void)p; (void)i; (void)tx; (void)rx; (void)pad;
	return 0;
}

static ssize_t sp_send(struct isotp_port *p, const uint8_t *b, size_t n)
{
	struct scriptport *s = p->impl;

	(void)b;
	if (s->eagain_once) {
		s->eagain_once = 0;
		return -EAGAIN;
	}
	s->sends++;
	return (ssize_t)n;
}

static ssize_t sp_recv(struct isotp_port *p, uint8_t *b, size_t cap)
{
	struct scriptport *s = p->impl;
	size_t n;

	if (s->recv_err) {
		int e = s->recv_err;

		s->recv_err = 0;
		return e;
	}
	if (s->head >= s->nq)
		return 0;
	n = s->ql[s->head] < cap ? s->ql[s->head] : cap;
	memcpy(b, s->q[s->head], n);
	s->head++;
	return (ssize_t)n;
}

static int sp_fd(const struct isotp_port *p) { (void)p; return -1; }
static void sp_close(struct isotp_port *p) { (void)p; }

static const struct isotp_port_ops script_ops = {
	.open = sp_open, .send = sp_send, .recv = sp_recv, .fd = sp_fd, .close = sp_close,
};

static void sp_push(struct scriptport *s, const uint8_t *d, size_t n)
{
	memcpy(s->q[s->nq], d, n);
	s->ql[s->nq] = n;
	s->nq++;
}

static enum uds_status cap_st;
static uint8_t cap_resp[64];
static size_t cap_len;
static int cap_calls;

static void cap_cb(void *ctx, enum uds_status st, const uint8_t *r, size_t n)
{
	(void)ctx;
	cap_st = st;
	cap_len = n;
	cap_calls++;
	if (r && n <= sizeof(cap_resp))
		memcpy(cap_resp, r, n);
}

static void sp_bind(struct scriptport *sp, struct isotp_port *p)
{
	memset(sp, 0, sizeof(*sp));
	memset(p, 0, sizeof(*p));
	p->ops = &script_ops;
	p->impl = sp;
	cap_calls = 0;
	cap_st = (enum uds_status)0xFF;
}

/* B item 1: on -EAGAIN the send is deferred and retried when the fd is
 * writable; the request is not lost. */
static void test_eagain_retries_on_writable(void)
{
	struct scriptport sp;
	struct isotp_port p;
	struct uds_client c;
	static const uint8_t req[3] = { 0x22, 0xFD, 0x00 };
	static const uint8_t good[4] = { 0x62, 0xFD, 0x00, 0x05 };

	sp_bind(&sp, &p);
	sp.eagain_once = 1;
	uds_set_p2_floor(0);
	uds_init(&c, &p, &L);
	TEST_ASSERT_EQUAL_INT(0, uds_request(&c, req, 3, cap_cb, NULL));
	TEST_ASSERT_TRUE(c.waiting_tx);      /* send deferred, not failed */
	TEST_ASSERT_EQUAL_UINT(0, sp.sends);
	sp_push(&sp, good, 4);
	uds_on_event(&c, 4u /* EPOLLOUT */);  /* writable: retransmit, then read */
	TEST_ASSERT_EQUAL_UINT(1, sp.sends);
	TEST_ASSERT_FALSE(c.waiting_tx);
	TEST_ASSERT_EQUAL_INT(UDS_OK, cap_st);
}

/* B item 2: a positive reply is matched by SID and its echoed identifier;
 * a stale reply to an earlier request is counted and discarded. */
static void test_positive_reply_matched_by_echo(void)
{
	struct scriptport sp;
	struct isotp_port p;
	struct uds_client c;
	static const uint8_t req[3] = { 0x22, 0xFD, 0x00 };
	static const uint8_t stale[4] = { 0x62, 0xFD, 0x10, 0x00 }; /* answers 22 FD10 */
	static const uint8_t good[4] = { 0x62, 0xFD, 0x00, 0x07 };

	sp_bind(&sp, &p);
	uds_set_p2_floor(0);
	uds_init(&c, &p, &L);
	TEST_ASSERT_EQUAL_INT(0, uds_request(&c, req, 3, cap_cb, NULL));
	sp_push(&sp, stale, 4);
	sp_push(&sp, good, 4);
	uds_on_event(&c, 1u);
	TEST_ASSERT_EQUAL_INT(1, cap_calls);         /* completed exactly once */
	TEST_ASSERT_EQUAL_INT(UDS_OK, cap_st);
	TEST_ASSERT_EQUAL_UINT8(0x00, cap_resp[2]);  /* the FD00 reply, not FD10 */
	TEST_ASSERT_EQUAL_UINT32(1, c.st.unexpected);

	/* a routine reply for the wrong routine id is also discarded */
	sp_bind(&sp, &p);
	uds_init(&c, &p, &L);
	{
		static const uint8_t rc[4] = { 0x31, 0x01, 0xFF, 0x01 };     /* check */
		static const uint8_t wrong[5] = { 0x71, 0x01, 0xFF, 0x00, 0x00 }; /* erase echo */
		static const uint8_t right[5] = { 0x71, 0x01, 0xFF, 0x01, 0x00 };

		TEST_ASSERT_EQUAL_INT(0, uds_request(&c, rc, 4, cap_cb, NULL));
		sp_push(&sp, wrong, 5);
		sp_push(&sp, right, 5);
		uds_on_event(&c, 1u);
		TEST_ASSERT_EQUAL_INT(UDS_OK, cap_st);
		TEST_ASSERT_EQUAL_UINT8(0x01, cap_resp[3]);
		TEST_ASSERT_EQUAL_UINT32(1, c.st.unexpected);
	}
}

/* B items 3 and 4: only a send-side ECOMM counts as tx_lost; a receive-side
 * error does not, and a later success clears last_tx_err. */
static void test_tx_lost_counts_send_errors_only(void)
{
	struct scriptport sp;
	struct isotp_port p;
	struct uds_client c;
	static const uint8_t req[3] = { 0x22, 0xFD, 0x00 };
	static const uint8_t good[4] = { 0x62, 0xFD, 0x00, 0x01 };

	sp_bind(&sp, &p);
	uds_set_p2_floor(0);
	uds_init(&c, &p, &L);

	/* a receive-side error is not a lost send */
	TEST_ASSERT_EQUAL_INT(0, uds_request(&c, req, 3, cap_cb, NULL));
	sp.recv_err = -EBADMSG;
	uds_on_event(&c, 1u);
	TEST_ASSERT_EQUAL_INT(UDS_TIMEOUT, cap_st);
	TEST_ASSERT_EQUAL_UINT32(0, c.st.tx_lost);
	TEST_ASSERT_EQUAL_INT(0, c.st.last_tx_err);

	/* a send-side ECOMM counts and is recorded */
	TEST_ASSERT_EQUAL_INT(0, uds_request(&c, req, 3, cap_cb, NULL));
	sp.recv_err = -ECOMM;
	uds_on_event(&c, 1u);
	TEST_ASSERT_EQUAL_UINT32(1, c.st.tx_lost);
	TEST_ASSERT_EQUAL_INT(-ECOMM, c.st.last_tx_err);

	/* a later success clears last_tx_err */
	TEST_ASSERT_EQUAL_INT(0, uds_request(&c, req, 3, cap_cb, NULL));
	sp_push(&sp, good, 4);
	uds_on_event(&c, 1u);
	TEST_ASSERT_EQUAL_INT(UDS_OK, cap_st);
	TEST_ASSERT_EQUAL_INT(0, c.st.last_tx_err);
}

static void noop_timer(void *ctx) { (void)ctx; }

/* B item 5: when no timer can be armed the request fails at once as a
 * timeout instead of waiting forever with a negative timer id. */
static void test_arm_without_timer_fails_request(void)
{
	struct loop lx;
	struct scriptport sp;
	struct isotp_port p;
	struct uds_client c;
	static const uint8_t req[3] = { 0x22, 0xFD, 0x00 };
	unsigned int i;

	TEST_ASSERT_EQUAL_INT(0, loop_init(&lx, fake_now));
	for (i = 0; i < LOOP_MAX_TIMERS; i++)
		TEST_ASSERT_GREATER_THAN_INT(0,
			loop_timer_add(&lx, 1000000, 0, noop_timer, NULL));
	sp_bind(&sp, &p);
	uds_set_p2_floor(0);
	uds_init(&c, &p, &lx);
	TEST_ASSERT_EQUAL_INT(0, uds_request(&c, req, 3, cap_cb, NULL));
	TEST_ASSERT_EQUAL_INT(1, cap_calls);        /* failed immediately */
	TEST_ASSERT_EQUAL_INT(UDS_TIMEOUT, cap_st);
	TEST_ASSERT_FALSE(c.busy);
	loop_close(&lx);
}

/* B item 9: a 0x78 near the 60 s mark extends the wait only to the limit,
 * not another full P2*, so the total is 60 s. */
static void test_pending_total_limited_to_60s(void)
{
	struct scriptport sp;
	struct isotp_port p;
	struct uds_client c;
	static const uint8_t req[3] = { 0x22, 0xFD, 0x00 };
	static const uint8_t p78[3] = { 0x7F, 0x22, 0x78 };
	uint64_t t0 = t_ns;

	sp_bind(&sp, &p);
	uds_set_p2_floor(0);
	uds_init(&c, &p, &L);
	TEST_ASSERT_EQUAL_INT(0, uds_request(&c, req, 3, cap_cb, NULL));
	/* a 0x78 at 59.5 s, still under the 60 s limit */
	t_ns = t0 + 59500ull * 1000000ull;
	sp_push(&sp, p78, 3);
	uds_on_event(&c, 1u);
	TEST_ASSERT_EQUAL_UINT32(1, c.st.pending_78);
	TEST_ASSERT_EQUAL_INT(0xFF, (int)cap_st);   /* extended, not finished */
	/* within 1 s the request times out: the extension was capped to the
	 * time left, not another 5 s P2* (which would fire at 64.5 s) */
	t_ns = t0 + 60600ull * 1000000ull;
	(void)loop_run_timers(&L);
	TEST_ASSERT_EQUAL_INT(1, cap_calls);
	TEST_ASSERT_EQUAL_INT(UDS_TIMEOUT, cap_st);
}

int main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_eagain_retries_on_writable);
	RUN_TEST(test_positive_reply_matched_by_echo);
	RUN_TEST(test_tx_lost_counts_send_errors_only);
	RUN_TEST(test_arm_without_timer_fails_request);
	RUN_TEST(test_pending_total_limited_to_60s);
	RUN_TEST(test_happy_path);
	RUN_TEST(test_bootloader_server_erase_form);
	RUN_TEST(test_application_without_fd10);
	RUN_TEST(test_commit_reset_after_confirm_request);
	RUN_TEST(test_self_committing_node);
	RUN_TEST(test_commit_on_fd00_confirm_bit);
	RUN_TEST(test_stale_confirm_bits_ignored);
	RUN_TEST(test_session_lost_restarts_at_erase);
	RUN_TEST(test_session_lost_retargets_other_slot);
	RUN_TEST(test_session_lost_retargets_recovery);
	RUN_TEST(test_session_lost_too_often_fails);
	RUN_TEST(test_p2_floor);
	RUN_TEST(test_no_confirm_request_no_success);
	RUN_TEST(test_response_pending_extends);
	RUN_TEST(test_pending_gap_over_p2star_times_out);
	RUN_TEST(test_silent_node_retries_then_resets);
	RUN_TEST(test_tester_present_cadence);
	RUN_TEST(test_block_sizing);
	RUN_TEST(test_bsc_wrap_and_resend);
	RUN_TEST(test_nrc_table);
	RUN_TEST(test_busy_retried);
	RUN_TEST(test_wrong_bsc_aborts);
	RUN_TEST(test_check_routine_failure);
	RUN_TEST(test_malformed_fd00_aborts);
	RUN_TEST(test_node_in_recovery_updated_into_slot_a);
	RUN_TEST(test_erase_status_failure_aborts);
	RUN_TEST(test_malformed_74_aborts);
	RUN_TEST(test_crc_mismatch_on_exit_aborts);
	RUN_TEST(test_bsc_mismatch_resends_then_aborts);
	RUN_TEST(test_commit_reply_lost);
	RUN_TEST(test_commit_reset_refused);
	RUN_TEST(test_updater_abort);
	RUN_TEST(test_rollback_detected);
	RUN_TEST(test_never_left_old_slot_is_rollback);
	RUN_TEST(test_silent_after_reset_is_failed);
	RUN_TEST(test_recovery_after_reset_is_failed);
	RUN_TEST(test_tampered_image_no_traffic);
	RUN_TEST(test_stage1_rejection_stored);
	RUN_TEST(test_store_schema_v1_migrates);
	RUN_TEST(test_unknown_key_no_traffic);
	RUN_TEST(test_low_counter_rejected_without_session);
	RUN_TEST(test_wrong_slot_build_rejected);
	return UNITY_END();
}
