// SPDX-License-Identifier: GPL-2.0-only
/*
 * KUnit tests for the ams AS7341 helpers: channel to SMUX phase and ADC,
 * integration time, saturation count and the SMUX tables.
 *
 * Copyright (C) Sameera Khatoon <sameerakhatoon05@gmail.com>
 */
#include <kunit/test.h>
#include <linux/iio/iio-gts-helper.h>
#include <linux/module.h>

#include "as7341.h"

static void as7341_test_chan_map(struct kunit *test)
{
	enum as7341_phase phase;
	unsigned int adc, ch;

	for (ch = 0; ch < 4; ch++) {
		KUNIT_ASSERT_EQ(test, as7341_chan_map(ch, AS7341_PHASE_HI, &phase, &adc), 0);
		KUNIT_EXPECT_EQ(test, phase, AS7341_PHASE_LO);
		KUNIT_EXPECT_EQ(test, adc, ch);
	}
	for (ch = 4; ch < 8; ch++) {
		KUNIT_ASSERT_EQ(test, as7341_chan_map(ch, AS7341_PHASE_LO, &phase, &adc), 0);
		KUNIT_EXPECT_EQ(test, phase, AS7341_PHASE_HI);
		KUNIT_EXPECT_EQ(test, adc, ch - 4);
	}
	/* Clear (8) and NIR (9) stay in whichever phase is loaded */
	KUNIT_ASSERT_EQ(test, as7341_chan_map(8, AS7341_PHASE_HI, &phase, &adc), 0);
	KUNIT_EXPECT_EQ(test, phase, AS7341_PHASE_HI);
	KUNIT_EXPECT_EQ(test, adc, 4U);
	KUNIT_ASSERT_EQ(test, as7341_chan_map(9, AS7341_PHASE_LO, &phase, &adc), 0);
	KUNIT_EXPECT_EQ(test, phase, AS7341_PHASE_LO);
	KUNIT_EXPECT_EQ(test, adc, 5U);
	KUNIT_EXPECT_EQ(test, as7341_chan_map(AS7341_NUM_CHAN, AS7341_PHASE_LO, &phase, &adc),
			-EINVAL);
}

static void as7341_test_integration_time(struct kunit *test)
{
	/* (ATIME + 1) x (ASTEP + 1) x 2.78 us */
	KUNIT_EXPECT_EQ(test, as7341_integration_us(0, 999), 2780U);
	KUNIT_EXPECT_EQ(test, as7341_integration_us(17, 999), 50040U);
	KUNIT_EXPECT_EQ(test, as7341_integration_us(143, 999), 400320U);
	/* the datasheet's example: ATIME 29, ASTEP 599 is 50 ms */
	KUNIT_EXPECT_EQ(test, as7341_integration_us(29, 599), 50040U);
	/* the longest: 256 x 65535 steps, no overflow */
	KUNIT_EXPECT_EQ(test, as7341_integration_us(255, 65534), 46639948U);
}

static void as7341_test_saturation(struct kunit *test)
{
	KUNIT_EXPECT_EQ(test, as7341_saturation_count(0, 999), 1000U);
	KUNIT_EXPECT_EQ(test, as7341_saturation_count(17, 999), 18000U);
	KUNIT_EXPECT_EQ(test, as7341_saturation_count(143, 999), 65535U);	/* 144000 clipped */
	KUNIT_EXPECT_EQ(test, as7341_saturation_count(255, 65534), 65535U);
}

static void as7341_test_smux_tables(struct kunit *test)
{
	const u8 *lo = as7341_smux_table(AS7341_PHASE_LO);
	const u8 *hi = as7341_smux_table(AS7341_PHASE_HI);
	unsigned int differ = 0, i;

	KUNIT_ASSERT_NOT_NULL(test, lo);
	KUNIT_ASSERT_NOT_NULL(test, hi);
	KUNIT_EXPECT_PTR_NE(test, lo, hi);
	for (i = 0; i < AS7341_SMUX_BYTES; i++)
		differ += lo[i] != hi[i];
	KUNIT_EXPECT_GT(test, differ, 0U);
	/* Clear and NIR are routed the same way in both phases */
	KUNIT_EXPECT_EQ(test, lo[8], hi[8]);
	KUNIT_EXPECT_EQ(test, lo[17], hi[17]);
	KUNIT_EXPECT_EQ(test, lo[19], hi[19]);
}

static void as7341_test_gts_itime_table(struct kunit *test)
{
	unsigned int count = 0, i;
	const struct iio_itime_sel_mul *t = as7341_itime_table(&count);

	KUNIT_ASSERT_NOT_NULL(test, t);
	KUNIT_EXPECT_GT(test, count, 0U);
	for (i = 0; i < count; i++)
		/* the declared integration time of every GTS row must equal what
		 * the driver programs ATIME from (ASTEP fixed at 999) */
		KUNIT_EXPECT_EQ(test, as7341_integration_us(t[i].sel, 999),
				(u32)t[i].time_us);
}

static struct kunit_case as7341_test_cases[] = {
	KUNIT_CASE(as7341_test_chan_map),
	KUNIT_CASE(as7341_test_gts_itime_table),
	KUNIT_CASE(as7341_test_integration_time),
	KUNIT_CASE(as7341_test_saturation),
	KUNIT_CASE(as7341_test_smux_tables),
	{ }
};

static struct kunit_suite as7341_test_suite = {
	.name = "iio-as7341",
	.test_cases = as7341_test_cases,
};

kunit_test_suite(as7341_test_suite);

MODULE_DESCRIPTION("KUnit tests for the ams AS7341 driver helpers");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("EXPORTED_FOR_KUNIT_TESTING");
