/* SPDX-License-Identifier: Apache-2.0 */
/* T-HOST-01, T-HOST-02, T-HOST-04: bit extraction, table decoding, E2E. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decode.h"
#include "unity.h"

static void hex8(const char *s, uint8_t d[8])
{
	for (int i = 0; i < 8; i++) {
		unsigned int b;

		sscanf(s + 2 * i, "%2x", &b);
		d[i] = (uint8_t)b;
	}
}

void setUp(void) {}
void tearDown(void) {}

/* T-HOST-01 and the bit-level half of T-HOST-02 */
static void test_extract_bits_against_cantools(void)
{
	FILE *f = fopen(VECTORS "/bits.txt", "r");
	char order, hex[17];
	int start, len, sgn, n = 0, intel = 0, moto = 0;
	long long want;

	TEST_ASSERT_NOT_NULL(f);
	while (fscanf(f, " %c %d %d %d %16s %lld", &order, &start, &len, &sgn, hex, &want) == 6) {
		uint8_t d[8], back[8];
		enum sig_order o = order == 'I' ? SIG_INTEL : SIG_MOTOROLA;
		int64_t got;
		char msg[96];

		hex8(hex, d);
		got = extract_bits(d, (uint16_t)start, (uint8_t)len, o, sgn != 0);
		snprintf(msg, sizeof(msg), "%c start %d len %d signed %d data %s", order, start,
			 len, sgn, hex);
		TEST_ASSERT_EQUAL_INT64_MESSAGE(want, got, msg);
		/* insert_bits writes back exactly the same field */
		memset(back, 0, 8);
		insert_bits(back, (uint16_t)start, (uint8_t)len, o, (uint64_t)got);
		TEST_ASSERT_EQUAL_INT64_MESSAGE(got, extract_bits(back, (uint16_t)start,
								 (uint8_t)len, o, sgn != 0), msg);
		n++;
		if (o == SIG_INTEL)
			intel++;
		else
			moto++;
	}
	fclose(f);
	TEST_ASSERT_GREATER_THAN(4000, n);
	TEST_ASSERT_GREATER_THAN(2000, intel);
	TEST_ASSERT_GREATER_THAN(500, moto);
}

static void test_extract_rejects_out_of_frame(void)
{
	uint8_t d[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

	TEST_ASSERT_EQUAL_INT64(0, extract_bits(d, 60, 8, SIG_INTEL, false));
	TEST_ASSERT_EQUAL_INT64(0, extract_bits(d, 0, 0, SIG_INTEL, false));
	TEST_ASSERT_EQUAL_INT64(0, extract_bits(d, 0, 33, SIG_INTEL, false));
	TEST_ASSERT_EQUAL_INT64(0, extract_bits(d, 56, 16, SIG_MOTOROLA, false));
}

/* T-HOST-02: every message of repo 3's DBC decodes as cantools decodes it */
static void test_table_matches_dbc(void)
{
	FILE *f = fopen(VECTORS "/dbc.txt", "r");
	char line[1024];
	int frames = 0, compared = 0;

	TEST_ASSERT_NOT_NULL(f);
	while (fgets(line, sizeof(line), f)) {
		char name[64], hex[17];
		unsigned int id;
		int off;
		uint8_t node;
		struct gw_frame fr;
		const struct can_msg_def *def;
		double v[16];
		char *p;

		if (sscanf(line, "%63s %x %16s %n", name, &id, hex, &off) != 3)
			continue;
		def = can_table_lookup(id, &node);
		TEST_ASSERT_NOT_NULL_MESSAGE(def, name);
		fr.can_id = id;
		fr.dlc = 8;
		hex8(hex, fr.data);
		TEST_ASSERT_EQUAL_INT((int)def->n_signals, decode_frame(def, &fr, v, 16));
		for (p = strtok(line + off, " \n"); p; p = strtok(NULL, " \n")) {
			char *eq = strchr(p, '=');
			double want;

			if (!eq)
				continue;
			*eq = '\0';
			want = strtod(eq + 1, NULL);
			for (size_t i = 0; i < def->n_signals; i++) {
				if (isnan(v[i]))
					continue; /* cantools has no "not available" */
				if (strcmp(def->signals[i].name, p) == 0) {
					char m[128];

					snprintf(m, sizeof(m), "%s.%s", name, p);
					TEST_ASSERT_DOUBLE_WITHIN_MESSAGE(1e-6 * fmax(1.0, fabs(want)),
									  want, v[i], m);
					compared++;
				}
			}
		}
		frames++;
	}
	fclose(f);
	TEST_ASSERT_GREATER_THAN(100, frames);
	TEST_ASSERT_GREATER_THAN(500, compared);
}

static void test_decode_wrong_dlc(void)
{
	uint8_t node;
	const struct can_msg_def *def = can_table_lookup(0x181, &node);
	struct gw_frame f = { .can_id = 0x181, .dlc = 6 };
	double v[16];

	TEST_ASSERT_NOT_NULL(def);
	TEST_ASSERT_EQUAL_UINT8(1, node);
	TEST_ASSERT_EQUAL_INT(-74 /* -EBADMSG */, decode_frame(def, &f, v, 16));
}

static void test_lookup_per_node_range(void)
{
	uint8_t node = 99;

	TEST_ASSERT_NOT_NULL(can_table_lookup(0x208, &node));
	TEST_ASSERT_EQUAL_UINT8(8, node);
	TEST_ASSERT_NULL(can_table_lookup(0x209, &node));   /* node 9 does not exist */
	TEST_ASSERT_NULL(can_table_lookup(0x200, &node));   /* node 0 neither */
	TEST_ASSERT_NOT_NULL(can_table_lookup(0x010, &node));
	TEST_ASSERT_EQUAL_UINT8(0, node);
}

/* Contract check value: crc8("123456789") = 0x4B (can-contract.md) */
static void test_crc8_check_value(void)
{
	TEST_ASSERT_EQUAL_HEX8(0x4B, crc8_j1850((const uint8_t *)"123456789", 9));
}

/* T-HOST-04: good, skipped counter, repeated counter, bad CRC */
static void test_e2e_sequence(void)
{
	struct e2e_state st = { 0 };
	struct gw_frame f = { .can_id = 0x181, .dlc = 8, .data = { 1, 2, 3, 4, 5, 6 } };

	e2e_seal(&f, 0, 3);
	TEST_ASSERT_EQUAL_INT(E2E_FIRST, e2e_check(&st, &f));
	e2e_seal(&f, 0, 4);
	TEST_ASSERT_EQUAL_INT(E2E_OK, e2e_check(&st, &f));
	TEST_ASSERT_EQUAL_INT(E2E_REPEATED, e2e_check(&st, &f));
	e2e_seal(&f, 0, 7);
	TEST_ASSERT_EQUAL_INT(E2E_SKIPPED, e2e_check(&st, &f));
	e2e_seal(&f, 0, 8);
	f.data[0] ^= 0x10;   /* corrupt after sealing */
	TEST_ASSERT_EQUAL_INT(E2E_BAD_CRC, e2e_check(&st, &f));
	/* wrap 15 -> 0 is in sequence */
	st.valid = true;
	st.last_counter = 15;
	f.data[0] ^= 0x10;
	e2e_seal(&f, 0, 0);
	TEST_ASSERT_EQUAL_INT(E2E_OK, e2e_check(&st, &f));
}

/* The CRC covers the identifier: the same payload under another node's id fails */
static void test_e2e_crc_covers_identifier(void)
{
	struct e2e_state st = { 0 };
	struct gw_frame f = { .can_id = 0x181, .dlc = 8 };

	e2e_seal(&f, 0, 1);
	f.can_id = 0x182;
	TEST_ASSERT_EQUAL_INT(E2E_BAD_CRC, e2e_check(&st, &f));
}

/* repo 3 v0.2.0: "not available" only for fields of 8 bits or more */
static void test_not_available(void)
{
	uint8_t node;
	const struct can_msg_def *env = can_table_lookup(0x181, &node);
	const struct can_msg_def *st = can_table_lookup(0x201, &node);
	struct gw_frame f = { .can_id = 0x181, .dlc = 8 };
	double v[16];

	/* temperature int16 0x7FFF, humidity and pressure 0xFFFF: all n/a */
	f.data[0] = 0xFF; f.data[1] = 0x7F;
	f.data[2] = 0xFF; f.data[3] = 0xFF;
	f.data[4] = 0xFF; f.data[5] = 0xFF;
	TEST_ASSERT_EQUAL_INT((int)env->n_signals, decode_frame(env, &f, v, 16));
	TEST_ASSERT_TRUE(isnan(v[0]) && isnan(v[1]) && isnan(v[2]));
	/* temperature 0xFFFF is -0.01 degC, a real value */
	f.data[1] = 0xFF;
	decode_frame(env, &f, v, 16);
	TEST_ASSERT_DOUBLE_WITHIN(1e-9, -0.01, v[0]);
	/* NODE_STATUS: every flag set and reset_cause 31 are real values */
	memset(f.data, 0, 8);
	f.can_id = 0x201;
	f.data[1] = 0xFF;
	f.data[5] = 0x0F;
	decode_frame(st, &f, v, 16);
	for (size_t i = 0; i < st->n_signals; i++)
		if (st->signals[i].length < 8)
			TEST_ASSERT_FALSE_MESSAGE(isnan(v[i]), st->signals[i].name);
}

int main(void)
{
	UNITY_BEGIN();
	RUN_TEST(test_extract_bits_against_cantools);
	RUN_TEST(test_extract_rejects_out_of_frame);
	RUN_TEST(test_table_matches_dbc);
	RUN_TEST(test_decode_wrong_dlc);
	RUN_TEST(test_lookup_per_node_range);
	RUN_TEST(test_crc8_check_value);
	RUN_TEST(test_e2e_sequence);
	RUN_TEST(test_e2e_crc_covers_identifier);
	RUN_TEST(test_not_available);
	return UNITY_END();
}
