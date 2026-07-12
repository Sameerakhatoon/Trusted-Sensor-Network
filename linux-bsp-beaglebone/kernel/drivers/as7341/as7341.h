/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * ams AS7341 spectral sensor: helpers shared with the KUnit tests.
 *
 * Copyright (C) Sameera Khatoon <sameerakhatoon05@gmail.com>
 */
#ifndef _AS7341_H_
#define _AS7341_H_

#include <linux/types.h>
#include <kunit/visibility.h>

#define AS7341_NUM_ADC		6
#define AS7341_NUM_CHAN		10	/* F1-F8, Clear, NIR */
#define AS7341_SMUX_BYTES	20

/**
 * enum as7341_phase - SMUX configuration
 * @AS7341_PHASE_LO: F1 to F4, Clear and NIR on ADC0 to ADC5
 * @AS7341_PHASE_HI: F5 to F8, Clear and NIR on ADC0 to ADC5
 */
enum as7341_phase {
	AS7341_PHASE_LO,
	AS7341_PHASE_HI,
};

#if IS_ENABLED(CONFIG_KUNIT)
struct iio_itime_sel_mul;
const u8 *as7341_smux_table(enum as7341_phase phase);
int as7341_chan_map(unsigned int chan, enum as7341_phase cur,
		    enum as7341_phase *phase, unsigned int *adc);
u32 as7341_integration_us(unsigned int atime, unsigned int astep);
u32 as7341_saturation_count(unsigned int atime, unsigned int astep);
const struct iio_itime_sel_mul *as7341_itime_table(unsigned int *count);
#endif

#endif /* _AS7341_H_ */
