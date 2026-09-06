/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T-HOST-07 (control protocol and peer check), T-HOST-08 (event loop
 * timers and the callback histogram), T-HOST-23 (MQTT payloads and the
 * bounded queue), plus the config parser and the IIO scan decoder.
 */
#include <stdio.h>
#include <math.h>
#include <string.h>

#include "config.h"
#include "ctl.h"
#include "iio_reader.h"
#include "json.h"
#include "crashrec.h"
#include "quiet.h"
#include "loop.h"
#include "uplink.h"
#include "unity.h"

static uint64_t t_ns;
static uint64_t fake_now(void) { return t_ns; }

void setUp(void) { t_ns = 0; }
void tearDown(void) {}

/* ---- T-HOST-08 ---------------------------------------------------------- */

static char order[16];
static int n_order;
static void mark(void *ctx) { order[n_order++] = *(const char *)ctx; }
static void slow(void *ctx) { (void)ctx; t_ns += 25000000; /* a 25 ms callback */ }

static void test_timer_ordering_and_periods(void)
{
	struct loop l;
	static const char a = 'a', b = 'b', c = 'c';
	int id;

	n_order = 0;
	TEST_ASSERT_EQUAL_INT(0, loop_init(&l, fake_now));
	(void)loop_timer_add(&l, 30, 0, mark, (void *)&c);
	(void)loop_timer_add(&l, 10, 0, mark, (void *)&a);
	(void)loop_timer_add(&l, 20, 100, mark, (void *)&b);
	id = loop_timer_add(&l, 15, 0, mark, (void *)&c);
	loop_timer_cancel(&l, id);
	t_ns = 25;
	TEST_ASSERT_EQUAL_INT(2, loop_run_timers(&l));
	t_ns = 130;
	TEST_ASSERT_EQUAL_INT(2, loop_run_timers(&l));   /* c once, b's second period */
	t_ns = 1000;   /* b missed several periods: runs once, no burst */
	TEST_ASSERT_EQUAL_INT(1, loop_run_timers(&l));
	order[n_order] = '\0';
	TEST_ASSERT_EQUAL_STRING("abcbb", order);
	loop_close(&l);
}

static void test_callback_histogram(void)
{
	struct loop l;

	TEST_ASSERT_EQUAL_INT(0, loop_init(&l, fake_now));
	loop_account(&l, 50000);        /* 0.05 ms */
	loop_account(&l, 3000000);      /* 3 ms */
	(void)loop_timer_add(&l, 0, 0, slow, NULL);
	(void)loop_run_timers(&l);      /* 25 ms */
	TEST_ASSERT_EQUAL_UINT64(1, l.stats.hist[0]);
	TEST_ASSERT_EQUAL_UINT64(1, l.stats.hist[3]);
	TEST_ASSERT_EQUAL_UINT64(1, l.stats.hist[6]);   /* 20..50 ms: a breach */
	TEST_ASSERT_EQUAL_UINT64(25000000, l.stats.max_ns);
	loop_close(&l);
}

/* ---- T-HOST-07 ---------------------------------------------------------- */

static bool fake_check(uid_t uid, gid_t gid, gid_t admin, uid_t self)
{
	return uid == 0 || uid == self || gid == admin;
}

static void echo_handler(void *ctx, const char *js, char *out, size_t cap)
{
	char cmd[32] = "";
	long node = -1;

	(void)ctx;
	(void)json_get_str(js, "cmd", cmd, sizeof(cmd));
	(void)json_get_int(js, "node", &node);
	snprintf(out, cap, "{\"ok\":true,\"cmd\":\"%s\",\"node\":%ld}", cmd, node);
}

static void test_ctl_peer_check(void)
{
	struct ctl c;
	char out[256];

	memset(&c, 0, sizeof(c));
	c.check = fake_check;
	c.handler = echo_handler;
	c.admin_gid = 990;
	c.self_uid = 1000;
	TEST_ASSERT_TRUE(ctl_process(&c, 0, 0, "{\"cmd\":\"status\"}", out, sizeof(out)));
	TEST_ASSERT_TRUE(ctl_process(&c, 1001, 990, "{\"cmd\":\"telemetry\",\"node\":3}", out,
				     sizeof(out)));
	TEST_ASSERT_EQUAL_STRING("{\"ok\":true,\"cmd\":\"telemetry\",\"node\":3}", out);
	TEST_ASSERT_FALSE(ctl_process(&c, 1002, 100, "{\"cmd\":\"update\"}", out, sizeof(out)));
	TEST_ASSERT_EQUAL_STRING("{\"ok\":false,\"error\":\"permission denied\"}", out);
	TEST_ASSERT_EQUAL_UINT(1, c.refused);
	TEST_ASSERT_EQUAL_UINT(2, c.served);
	/* the real check never trusts a gid of -1 for "no admin group" */
	TEST_ASSERT_FALSE(ctl_default_peer_check(65534, 65534, (gid_t)-1, 1000));
	TEST_ASSERT_TRUE(ctl_default_peer_check(0, 0, (gid_t)-1, 1000));
}

static void test_json_fields(void)
{
	char s[64], arr[2][256];
	long v;

	TEST_ASSERT_EQUAL_INT(6, json_get_str("{\"a\":1,\"cmd\":\"update\"}", "cmd", s, sizeof(s)));
	TEST_ASSERT_EQUAL_STRING("update", s);
	TEST_ASSERT_EQUAL_INT(0, json_get_int("{ \"node\" : 7 , \"x\":[1,2]}", "node", &v));
	TEST_ASSERT_EQUAL_INT(7, v);
	TEST_ASSERT_EQUAL_INT(2, json_get_str_array("{\"images\":[\"/a\",\"/b\\\"c\"]}", "images",
						    arr, 2));
	TEST_ASSERT_EQUAL_STRING("/b\"c", arr[1]);
	/* a key inside a nested object is not a top-level key */
	TEST_ASSERT_EQUAL_INT(-1, json_get_int("{\"o\":{\"node\":1}}", "node", &v));
	TEST_ASSERT_EQUAL_INT(-1, json_get_str("{\"cmd\":\"unterminated}", "cmd", s, sizeof(s)));
	TEST_ASSERT_EQUAL_INT(-1, json_get_str("[\"cmd\"]", "cmd", s, sizeof(s)));
	TEST_ASSERT_EQUAL_INT(-1, json_get_str_array("{\"images\":[\"a\",\"b\",\"c\"]}", "images",
						     arr, 2));
	TEST_ASSERT_EQUAL_INT(-1, json_get_int("{\"node\":\"7\"}", "node", &v));
}

static void test_json_writer_bounds(void)
{
	char buf[16];
	struct jbuf b;

	jb_init(&b, buf, sizeof(buf));
	jb_str(&b, "a\"b\n");
	TEST_ASSERT_EQUAL_STRING("\"a\\\"b\\n\"", buf);
	jb_printf(&b, "%s", "0123456789");
	TEST_ASSERT_TRUE(b.overflow);
	TEST_ASSERT_TRUE(strlen(buf) < sizeof(buf));
}

/* M13e found "nan" in gwctl telemetry: a "not available" signal decodes to
 * NaN, and the telemetry command printed it with %g. */
static void test_json_numbers(void)
{
	char buf[64];
	struct jbuf b;

	jb_init(&b, buf, sizeof(buf));
	jb_num(&b, 23.45);
	jb_raw(&b, ",");
	jb_num(&b, NAN);
	jb_raw(&b, ",");
	jb_num(&b, -INFINITY);
	jb_raw(&b, ",");
	jb_num(&b, 0);
	TEST_ASSERT_EQUAL_STRING("23.45,null,null,0", buf);
}

/* ---- bus-wide quiet mode ---------------------------------------------------- */

static void test_quiet_bus_rules(void)
{
	struct bus_quiet q;

	memset(&q, 0, sizeof(q));
	TEST_ASSERT_TRUE(bq_may_transmit(&q));
	bq_enter(&q, 600, 1000);
	TEST_ASSERT_FALSE(bq_may_transmit(&q));        /* heartbeat paused */
	/* a node's last RUNNING status before it goes quiet does not wake */
	TEST_ASSERT_FALSE(bq_on_status(&q, 1, 1));
	TEST_ASSERT_FALSE(bq_on_status(&q, 1, NODE_STATE_QUIET));
	TEST_ASSERT_FALSE(bq_on_status(&q, 2, NODE_STATE_QUIET));
	TEST_ASSERT_FALSE(q.reported_quiet[3]);
	/* a node that never reported QUIET (no 0xFF02) cannot wake the bus */
	TEST_ASSERT_FALSE(bq_on_status(&q, 3, 1));
	TEST_ASSERT_TRUE(q.quiet);
	/* node 2's own timeout: it wakes and reports RUNNING; the bus is awake */
	TEST_ASSERT_TRUE(bq_on_status(&q, 2, 1));
	TEST_ASSERT_TRUE(bq_may_transmit(&q));
	TEST_ASSERT_EQUAL_UINT(1, q.wakes);
	/* nothing changes once awake */
	TEST_ASSERT_FALSE(bq_on_status(&q, 1, 1));
	/* gwctl wake */
	bq_enter(&q, 0, 2000);
	TEST_ASSERT_EQUAL_UINT16(0, q.timeout_s);
	TEST_ASSERT_FALSE(q.reported_quiet[2]);        /* a new quiet period */
	bq_wake(&q);
	TEST_ASSERT_TRUE(bq_may_transmit(&q));
	TEST_ASSERT_EQUAL_UINT(2, q.wakes);
	bq_wake(&q);                                   /* waking an awake bus */
	TEST_ASSERT_EQUAL_UINT(2, q.wakes);
	TEST_ASSERT_FALSE(bq_on_status(&q, 0, 1));     /* node 0 is the gateway */
}

/* ---- DID 0xFD23 crash record, layouts 1 and 2 ------------------------------ */

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

/* header + repo 1 record (first len bytes) + optional 128-byte extension */
static size_t crash_payload(uint8_t *d, uint8_t version, uint16_t len, bool ext)
{
	uint8_t *r = &d[4];

	memset(d, 0, 4 + CRASHREC_FULL + CRASHREC_EXT);
	d[0] = version;
	d[1] = 0x01; /* valid */
	d[2] = (uint8_t)len;
	d[3] = (uint8_t)(len >> 8);
	r[24] = 3;                       /* BusFault */
	put32(&r[64 + 4 * 5], 0x08021235u); /* lr */
	put32(&r[64 + 4 * 6], 0x0802a1f0u); /* pc */
	put32(&r[64 + 4 * 7], 0x21000000u); /* xpsr */
	put32(&r[96], 0x00008200u);      /* cfsr: PRECISERR, BFARVALID */
	put32(&r[108], 0x20030000u);     /* bfar */
	put32(&r[132], 0);               /* assert line */
	memcpy(&r[136], "uds_server", 10);
	r[136 + 12] = 7;                 /* trace id */
	r[136 + 13] = 4;                 /* task index */
	r[136 + 14] = 0;                 /* vectactive */
	r[136 + 15] = 'R';
	put32(&r[152], 0x20001000u);
	return 4u + len + (ext ? CRASHREC_EXT : 0);
}

static void test_crashrec_layout_2(void)
{
	static uint8_t d[4 + CRASHREC_FULL + CRASHREC_EXT];
	struct crash_record c;
	size_t n = crash_payload(d, 2, CRASHREC_FULL, true);

	TEST_ASSERT_EQUAL_size_t(548, n);       /* repo 3 */
	TEST_ASSERT_EQUAL_INT(0, crashrec_parse(d, n, &c));
	TEST_ASSERT_TRUE(c.valid && c.have_full && c.have_ext && c.have_task);
	TEST_ASSERT_EQUAL_STRING("BusFault", crashrec_reason_name(c.reason));
	TEST_ASSERT_EQUAL_HEX32(0x0802a1f0u, c.regs[6]);
	TEST_ASSERT_EQUAL_HEX32(0x20030000u, c.bfar);
	TEST_ASSERT_EQUAL_STRING("uds_server", c.task);
	TEST_ASSERT_EQUAL_UINT8(4, c.task_index);
	TEST_ASSERT_EQUAL_HEX32(0x20001000u, c.stack_base);
}

static void test_crashrec_layout_1_truncated(void)
{
	static uint8_t d[4 + CRASHREC_FULL + CRASHREC_EXT];
	struct crash_record c;
	size_t n = crash_payload(d, 1, 124, true);

	TEST_ASSERT_EQUAL_size_t(256, n);       /* the old 256-byte cap */
	TEST_ASSERT_EQUAL_INT(0, crashrec_parse(d, n, &c));
	TEST_ASSERT_TRUE(c.valid && c.have_regs && c.have_fault && c.have_ext);
	TEST_ASSERT_FALSE(c.have_full);         /* no assert fields, task or stack */
	TEST_ASSERT_FALSE(c.have_task);
	TEST_ASSERT_EQUAL_HEX32(0x0802a1f0u, c.regs[6]);
	TEST_ASSERT_EQUAL_HEX32(0x00008200u, c.cfsr);
}

static void test_crashrec_none_and_bad(void)
{
	static uint8_t d[4 + CRASHREC_FULL + CRASHREC_EXT];
	static const uint8_t none2[4] = { 2, 0x02, 0, 0 };
	static const uint8_t none1[4] = { 1, 0x00, 0, 0 };
	struct crash_record c;
	char buf[512];
	struct jbuf b;

	TEST_ASSERT_EQUAL_INT(0, crashrec_parse(none2, 4, &c));
	TEST_ASSERT_FALSE(c.valid);
	TEST_ASSERT_TRUE(c.acknowledged);
	TEST_ASSERT_EQUAL_INT(0, crashrec_parse(none1, 4, &c));
	TEST_ASSERT_FALSE(c.valid);
	/* an unknown layout, a short header, a record shorter than its L */
	crash_payload(d, 3, CRASHREC_FULL, true);
	TEST_ASSERT_LESS_THAN_INT(0, crashrec_parse(d, 548, &c));
	TEST_ASSERT_LESS_THAN_INT(0, crashrec_parse(none2, 3, &c));
	crash_payload(d, 2, CRASHREC_FULL, true);
	TEST_ASSERT_LESS_THAN_INT(0, crashrec_parse(d, 300, &c));
	/* the JSON gwctl prints */
	TEST_ASSERT_EQUAL_INT(0, crashrec_parse(d, 548, &c));
	jb_init(&b, buf, sizeof(buf));
	crashrec_json(&b, &c);
	TEST_ASSERT_FALSE(b.overflow);
	TEST_ASSERT_NOT_NULL(strstr(buf, "\"reason\":\"BusFault\""));
	TEST_ASSERT_NOT_NULL(strstr(buf, "\"task\":\"uds_server\""));
	TEST_ASSERT_NOT_NULL(strstr(buf, "\"truncated\":false"));
}

/* ---- config ------------------------------------------------------------- */

static void test_config(void)
{
	struct gw_config c;

	config_defaults(&c);
	TEST_ASSERT_EQUAL_INT(0, config_parse(&c, "# comment\ncan_if = can1\n\nmax_rows=10\n"
					      "mqtt = yes\nmqtt_port = 18883\n"));
	TEST_ASSERT_EQUAL_STRING("can1", c.can_if);
	TEST_ASSERT_EQUAL_UINT64(10, c.max_rows);
	TEST_ASSERT_TRUE(c.uplink.enabled);
	TEST_ASSERT_EQUAL_INT(18883, c.uplink.port);
	TEST_ASSERT_EQUAL_INT(2, config_parse(&c, "can_if=x\nbogus=1\n"));
	TEST_ASSERT_EQUAL_INT(1, config_parse(&c, "mqtt_port=70000\n"));
	TEST_ASSERT_EQUAL_INT(1, config_parse(&c, "mqtt=maybe\n"));
	TEST_ASSERT_EQUAL_INT(1, config_parse(&c, "no equals sign\n"));
}

/* ---- T-HOST-23 ---------------------------------------------------------- */

static void test_uplink_payloads(void)
{
	static const char *const names[] = { "temperature", "humidity" };
	const double v[] = { 23.45, 0.0 / 0.0 };
	char out[256];

	TEST_ASSERT_GREATER_THAN(0, uplink_fmt_telemetry(out, sizeof(out), 1, 1731500000, names,
							 v, 2));
	TEST_ASSERT_EQUAL_STRING(
		"{\"node\":1,\"ts\":1731500000,\"v\":{\"temperature\":23.45,\"humidity\":null}}", out);
	TEST_ASSERT_GREATER_THAN(0, uplink_fmt_event(out, sizeof(out), 5, 0, "tamper", "a\"b"));
	TEST_ASSERT_EQUAL_STRING("{\"ts\":5,\"node\":0,\"type\":\"tamper\",\"detail\":\"a\\\"b\"}",
				 out);
	TEST_ASSERT_GREATER_THAN(0, uplink_fmt_status(out, sizeof(out), false, "0.1.0"));
	TEST_ASSERT_EQUAL_STRING("{\"state\":\"offline\",\"version\":\"0.1.0\"}", out);
	TEST_ASSERT_EQUAL_INT(-1, uplink_fmt_telemetry(out, 20, 1, 1, names, v, 2));
}

static void test_uplink_queue_bound(void)
{
	static struct uplink_queue q;
	char p[16];

	uq_init(&q);
	for (int i = 0; i < UPLINK_QUEUE + 10; i++) {
		snprintf(p, sizeof(p), "%d", i);
		uq_push(&q, "t", p, 1);
	}
	TEST_ASSERT_EQUAL_UINT(UPLINK_QUEUE, q.len);
	TEST_ASSERT_EQUAL_UINT64(10, q.dropped);
	TEST_ASSERT_EQUAL_STRING("10", uq_peek(&q)->payload);   /* oldest kept */
	uq_pop(&q);
	TEST_ASSERT_EQUAL_STRING("11", uq_peek(&q)->payload);
}

/* ---- IIO ---------------------------------------------------------------- */

static void test_iio_type_strings(void)
{
	struct iio_chan c;

	TEST_ASSERT_EQUAL_INT(0, iio_parse_type("le:u16/16>>0", &c));
	TEST_ASSERT_FALSE(c.is_signed);
	TEST_ASSERT_EQUAL_UINT(16, c.storage);
	TEST_ASSERT_EQUAL_INT(0, iio_parse_type("le:s64/64>>0", &c));
	TEST_ASSERT_TRUE(c.is_signed);
	TEST_ASSERT_EQUAL_INT(0, iio_parse_type("be:s12/16>>4", &c));
	TEST_ASSERT_TRUE(c.big_endian);
	TEST_ASSERT_EQUAL_UINT(4, c.shift);
	TEST_ASSERT_NOT_EQUAL(0, iio_parse_type("le:u17/16>>0", &c));
	TEST_ASSERT_NOT_EQUAL(0, iio_parse_type("garbage", &c));
}

static void test_iio_scan_layout_and_feed(void)
{
	struct iio_reader r;
	uint8_t scan[32];

	memset(&r, 0, sizeof(r));
	/* ten u16 channels and the s64 timestamp, as the AS7341 driver exports */
	for (int i = 0; i < 10; i++) {
		snprintf(r.ch[i].name, sizeof(r.ch[i].name), "in_intensity%d", i);
		TEST_ASSERT_EQUAL_INT(0, iio_parse_type("le:u16/16>>0", &r.ch[i]));
		r.ch[i].offset = (unsigned int)(2 * i);
	}
	snprintf(r.ch[10].name, sizeof(r.ch[10].name), "in_timestamp");
	TEST_ASSERT_EQUAL_INT(0, iio_parse_type("le:s64/64>>0", &r.ch[10]));
	r.ch[10].offset = 24;   /* 20 bytes of samples, padded to 8 */
	r.n_ch = 11;
	r.scan_bytes = 32;
	memset(scan, 0, sizeof(scan));
	scan[0] = 0x34;
	scan[1] = 0x12;
	scan[18] = 0xFF;
	scan[19] = 0xFF;
	scan[24] = 0x01;
	scan[28] = 0x02;
	TEST_ASSERT_EQUAL_INT(0, iio_feed(&r, scan, 10));   /* partial */
	TEST_ASSERT_EQUAL_INT(1, iio_feed(&r, scan + 10, 22));
	TEST_ASSERT_EQUAL_DOUBLE(0x1234, r.latest[0]);
	TEST_ASSERT_EQUAL_DOUBLE(65535, r.latest[9]);
	TEST_ASSERT_EQUAL_UINT64(0x0000000200000001ull, r.latest_ts);
}

static void test_iio_event_decoding(void)
{
	/* IIO_UNMOD_EVENT_CODE(IIO_INTENSITY, 0, IIO_EV_TYPE_THRESH, IIO_EV_DIR_RISING):
	 * type << 56 | dir << 48 | chan_type << 32 */
	uint64_t id = (0ull << 56) | (1ull << 48) | (7ull << 32);
	uint8_t ev[16];
	bool rising = false;

	memcpy(ev, &id, 8);
	memset(ev + 8, 0, 8);
	TEST_ASSERT_TRUE(iio_event_is_threshold(ev, &rising));
	TEST_ASSERT_TRUE(rising);
	id = (0ull << 56) | (2ull << 48) | (7ull << 32);
	memcpy(ev, &id, 8);
	TEST_ASSERT_TRUE(iio_event_is_threshold(ev, &rising));
	TEST_ASSERT_FALSE(rising);
	id = (1ull << 56) | (1ull << 48) | (7ull << 32);   /* magnitude, not threshold */
	memcpy(ev, &id, 8);
	TEST_ASSERT_FALSE(iio_event_is_threshold(ev, &rising));
}

int main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_timer_ordering_and_periods);
	RUN_TEST(test_callback_histogram);
	RUN_TEST(test_ctl_peer_check);
	RUN_TEST(test_json_fields);
	RUN_TEST(test_json_writer_bounds);
	RUN_TEST(test_json_numbers);
	RUN_TEST(test_quiet_bus_rules);
	RUN_TEST(test_crashrec_layout_2);
	RUN_TEST(test_crashrec_layout_1_truncated);
	RUN_TEST(test_crashrec_none_and_bad);
	RUN_TEST(test_config);
	RUN_TEST(test_uplink_payloads);
	RUN_TEST(test_uplink_queue_bound);
	RUN_TEST(test_iio_type_strings);
	RUN_TEST(test_iio_scan_layout_and_feed);
	RUN_TEST(test_iio_event_decoding);
	return UNITY_END();
}
