// SPDX-License-Identifier: GPL-2.0-only
/*
 * ams AS7341 11-channel spectral sensor
 *
 * Eight visible channels (F1 to F8, 415 nm to 680 nm), clear and near
 * infrared are read through six ADCs. A switch matrix (SMUX) connects
 * photodiodes to ADCs, so the driver measures in two phases: F1 to F4 and
 * F5 to F8, each with clear and NIR.
 *
 * Datasheet: https://ams-osram.com/products/sensor-solutions/ambient-light-color-spectral-proximity-sensors/ams-as7341-11-channel-spectral-color-sensor
 *
 * Copyright (C) Sameera Khatoon <sameerakhatoon05@gmail.com>
 */

#include <linux/array_size.h>
#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/cleanup.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/iio/buffer.h>
#include <linux/iio/events.h>
#include <linux/iio/iio.h>
#include <linux/iio/iio-gts-helper.h>
#include <linux/iio/trigger.h>
#include <linux/iio/trigger_consumer.h>
#include <linux/iio/triggered_buffer.h>
#include <linux/math64.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pm.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/types.h>
#include <linux/units.h>

#include <asm/byteorder.h>

#include "as7341.h"

#define AS7341_REG_SMUX_RAM	0x00	/* 20 bytes, write-only */
#define AS7341_REG_ENABLE	0x80
#define AS7341_ENABLE_PON	BIT(0)
#define AS7341_ENABLE_SP_EN	BIT(1)
#define AS7341_ENABLE_SMUXEN	BIT(4)
#define AS7341_REG_ATIME	0x81
#define AS7341_REG_SP_TH_L	0x84	/* 16 bits, little endian */
#define AS7341_REG_SP_TH_H	0x86
#define AS7341_REG_ID		0x92
#define AS7341_ID_MASK		GENMASK(7, 2)
#define AS7341_ID		0x09
#define AS7341_REG_STATUS	0x93
#define AS7341_STATUS_AINT	BIT(3)
#define AS7341_REG_ASTATUS	0x94
#define AS7341_ASTATUS_ASAT	BIT(7)
#define AS7341_REG_CH0_DATA_L	0x95
#define AS7341_REG_STATUS2	0xA3
#define AS7341_REG_STATUS3	0xA4
#define AS7341_STATUS3_INT_SP_H	BIT(5)
#define AS7341_STATUS3_INT_SP_L	BIT(4)
#define AS7341_STATUS2_AVALID	BIT(6)
#define AS7341_STATUS2_ASAT_DIG	BIT(4)
#define AS7341_STATUS2_ASAT_ANA	BIT(3)
#define AS7341_REG_CFG0		0xA9
#define AS7341_REG_CFG1		0xAA
#define AS7341_CFG1_AGAIN	GENMASK(4, 0)
#define AS7341_REG_CFG6		0xAF
#define AS7341_CFG6_SMUX_CMD	GENMASK(4, 3)
#define AS7341_SMUX_CMD_WRITE	2
#define AS7341_REG_CFG12	0xB5
#define AS7341_CFG12_SP_TH_CH	GENMASK(2, 0)
#define AS7341_REG_PERS		0xBD
#define AS7341_PERS_APERS	GENMASK(3, 0)
#define AS7341_REG_ASTEP_L	0xCA
#define AS7341_REG_INTENAB	0xF9
#define AS7341_INTENAB_SP_IEN	BIT(3)
#define AS7341_REG_FDATA_H	0xFF

/* ASTEP = 999 makes one ATIME step 1000 x 2.78 us = 2.78 ms */
#define AS7341_ASTEP_DEFAULT	999
#define AS7341_ATIME_DEFAULT	17	/* 18 x 2.78 ms = 50.04 ms */
#define AS7341_AGAIN_DEFAULT	8	/* 128x */

#define AS7341_SMUX_TIMEOUT_US	(100 * USEC_PER_MSEC)
#define AS7341_AUTOSUSPEND_MS	2000
/* Clear is on ADC4 in both phases, so thresholds watch ADC4 */
#define AS7341_TH_ADC		4

/* APERS: consecutive out-of-range integrations before an interrupt */
static const u8 as7341_apers_count[] = {
	0, 1, 2, 3, 5, 10, 15, 20, 25, 30, 35, 40, 45, 50, 55, 60,
};

/*
 * Gains run from 0.5x to 512x in eleven steps. The GTS helpers need
 * integers, so every gain is doubled: selector n means a gain of 2^n / 2.
 */
static const struct iio_gain_sel_pair as7341_gains[] = {
	GAIN_SCALE_GAIN(1, 0),		/* 0.5x */
	GAIN_SCALE_GAIN(2, 1),
	GAIN_SCALE_GAIN(4, 2),
	GAIN_SCALE_GAIN(8, 3),
	GAIN_SCALE_GAIN(16, 4),
	GAIN_SCALE_GAIN(32, 5),
	GAIN_SCALE_GAIN(64, 6),
	GAIN_SCALE_GAIN(128, 7),
	GAIN_SCALE_GAIN(256, 8),
	GAIN_SCALE_GAIN(512, 9),
	GAIN_SCALE_GAIN(1024, 10),	/* 512x */
};

/*
 * Integration time is (ATIME + 1) x (ASTEP + 1) x 2.78 us. ASTEP stays at
 * 999, ATIME is the selector, and the counts grow linearly with ATIME + 1.
 */
static const struct iio_itime_sel_mul as7341_itimes[] = {
	GAIN_SCALE_ITIME_US(400320, 143, 144),
	GAIN_SCALE_ITIME_US(200160, 71, 72),
	GAIN_SCALE_ITIME_US(100080, 35, 36),
	GAIN_SCALE_ITIME_US(50040, 17, 18),
	GAIN_SCALE_ITIME_US(22240, 7, 8),
	GAIN_SCALE_ITIME_US(11120, 3, 4),
	GAIN_SCALE_ITIME_US(5560, 1, 2),
	GAIN_SCALE_ITIME_US(2780, 0, 1),
};

/*
 * SMUX RAM images for the two phases. Values from the ams SMUX
 * application note; the order of the ADCs they select is the order of the
 * data registers: F1 F2 F3 F4 Clear NIR, and F5 F6 F7 F8 Clear NIR.
 */
static const u8 as7341_smux_lo[AS7341_SMUX_BYTES] = {
	0x30, 0x01, 0x00, 0x00, 0x00, 0x42, 0x00, 0x00, 0x50, 0x00,
	0x00, 0x00, 0x20, 0x04, 0x00, 0x30, 0x01, 0x50, 0x00, 0x06,
};

static const u8 as7341_smux_hi[AS7341_SMUX_BYTES] = {
	0x00, 0x00, 0x00, 0x40, 0x02, 0x00, 0x10, 0x03, 0x50, 0x10,
	0x03, 0x00, 0x00, 0x00, 0x24, 0x00, 0x00, 0x50, 0x00, 0x06,
};

VISIBLE_IF_KUNIT const u8 *as7341_smux_table(enum as7341_phase phase)
{
	return phase == AS7341_PHASE_HI ? as7341_smux_hi : as7341_smux_lo;
}
EXPORT_SYMBOL_IF_KUNIT(as7341_smux_table);

VISIBLE_IF_KUNIT int as7341_chan_map(unsigned int chan, enum as7341_phase cur,
				     enum as7341_phase *phase, unsigned int *adc)
{
	if (chan < 4) {			/* F1 to F4 */
		*phase = AS7341_PHASE_LO;
		*adc = chan;
	} else if (chan < 8) {		/* F5 to F8 */
		*phase = AS7341_PHASE_HI;
		*adc = chan - 4;
	} else if (chan < AS7341_NUM_CHAN) {
		/* Clear and NIR are wired in both phases: keep the current one */
		*phase = cur;
		*adc = chan - 4;
	} else {
		return -EINVAL;
	}
	return 0;
}
EXPORT_SYMBOL_IF_KUNIT(as7341_chan_map);

/* Integration time in microseconds, rounded down. */
VISIBLE_IF_KUNIT u32 as7341_integration_us(unsigned int atime, unsigned int astep)
{
	return div_u64((u64)(atime + 1) * (astep + 1) * 2780, 1000);
}
EXPORT_SYMBOL_IF_KUNIT(as7341_integration_us);

/* Full-scale count: the ADC counts one per step, up to 16 bits. */
VISIBLE_IF_KUNIT u32 as7341_saturation_count(unsigned int atime, unsigned int astep)
{
	u64 steps = (u64)(atime + 1) * (astep + 1);

	return steps > U16_MAX ? U16_MAX : (u32)steps;
}
EXPORT_SYMBOL_IF_KUNIT(as7341_saturation_count);

/* The GTS integration-time table, so a KUnit test can check every row against
 * as7341_integration_us(), the helper the driver programs ATIME from. */
VISIBLE_IF_KUNIT const struct iio_itime_sel_mul *as7341_itime_table(unsigned int *count)
{
	*count = ARRAY_SIZE(as7341_itimes);
	return as7341_itimes;
}
EXPORT_SYMBOL_IF_KUNIT(as7341_itime_table);

/**
 * struct as7341_data - driver state
 * @regmap: register map (8-bit address, 8-bit value)
 * @dev: parent device, for logging
 * @lock: serialises SMUX writes, measurements and configuration
 * @gts: gain-time-scale helper state
 * @phase: which SMUX phase is configured
 * @phase_valid: false until the first SMUX write, and after a power cycle
 * @trig: data-ready trigger, NULL when no interrupt is described
 * @own_running: the buffer runs on @trig and the IRQ thread drives phases
 * @events_on: Clear channel threshold events are enabled
 * @apers: persistence setting for events (APERS)
 * @scan: one full scan, filled across both phases, plus its timestamp
 */
struct as7341_data {
	struct regmap *regmap;
	struct device *dev;
	struct mutex lock; /* SMUX, measurements and configuration */
	struct iio_gts gts;
	enum as7341_phase phase;
	bool phase_valid;
	struct iio_trigger *trig;
	bool own_running;
	bool events_on;
	u8 apers;
	struct {
		__le16 chan[AS7341_NUM_CHAN];
		aligned_s64 timestamp;
	} scan;
};

#define AS7341_CHAN_COMMON						\
	.type = IIO_INTENSITY,						\
	.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),			\
	.info_mask_shared_by_all = BIT(IIO_CHAN_INFO_SCALE) |		\
				   BIT(IIO_CHAN_INFO_INT_TIME),		\
	.info_mask_shared_by_all_available = BIT(IIO_CHAN_INFO_SCALE) |	\
					     BIT(IIO_CHAN_INFO_INT_TIME), \
	.scan_type = {							\
		.sign = 'u',						\
		.realbits = 16,						\
		.storagebits = 16,					\
		.endianness = IIO_LE,					\
	}

static const struct iio_event_spec as7341_events[] = {
	{
		.type = IIO_EV_TYPE_THRESH,
		.dir = IIO_EV_DIR_RISING,
		.mask_separate = BIT(IIO_EV_INFO_VALUE),
	}, {
		.type = IIO_EV_TYPE_THRESH,
		.dir = IIO_EV_DIR_FALLING,
		.mask_separate = BIT(IIO_EV_INFO_VALUE),
	}, {
		.type = IIO_EV_TYPE_THRESH,
		.dir = IIO_EV_DIR_EITHER,
		.mask_separate = BIT(IIO_EV_INFO_ENABLE) | BIT(IIO_EV_INFO_PERIOD),
	},
};

/*
 * IIO has no wavelength modifier, so F1 to F8 are indexed intensity
 * channels with labels; mapping them onto red, green and blue would be
 * wrong. Clear and NIR use the existing light modifiers.
 */
static const struct iio_chan_spec as7341_channels[] = {
	{ AS7341_CHAN_COMMON, .indexed = 1, .channel = 0, .address = 0, .scan_index = 0 },
	{ AS7341_CHAN_COMMON, .indexed = 1, .channel = 1, .address = 1, .scan_index = 1 },
	{ AS7341_CHAN_COMMON, .indexed = 1, .channel = 2, .address = 2, .scan_index = 2 },
	{ AS7341_CHAN_COMMON, .indexed = 1, .channel = 3, .address = 3, .scan_index = 3 },
	{ AS7341_CHAN_COMMON, .indexed = 1, .channel = 4, .address = 4, .scan_index = 4 },
	{ AS7341_CHAN_COMMON, .indexed = 1, .channel = 5, .address = 5, .scan_index = 5 },
	{ AS7341_CHAN_COMMON, .indexed = 1, .channel = 6, .address = 6, .scan_index = 6 },
	{ AS7341_CHAN_COMMON, .indexed = 1, .channel = 7, .address = 7, .scan_index = 7 },
	{ AS7341_CHAN_COMMON, .modified = 1, .channel2 = IIO_MOD_LIGHT_CLEAR,
	  .address = 8, .scan_index = 8,
	  .event_spec = as7341_events, .num_event_specs = ARRAY_SIZE(as7341_events) },
	{ AS7341_CHAN_COMMON, .modified = 1, .channel2 = IIO_MOD_LIGHT_IR,
	  .address = 9, .scan_index = 9 },
	IIO_CHAN_SOFT_TIMESTAMP(AS7341_NUM_CHAN),
};

/* Both phases are always measured: a scan holds every channel. */
static const unsigned long as7341_scan_masks[] = {
	GENMASK(AS7341_NUM_CHAN - 1, 0),
	0
};

static const char * const as7341_labels[AS7341_NUM_CHAN] = {
	"F1_415nm", "F2_445nm", "F3_480nm", "F4_515nm",
	"F5_555nm", "F6_590nm", "F7_630nm", "F8_680nm",
	"Clear", "NIR",
};

static int as7341_smux_write(struct as7341_data *data, enum as7341_phase phase)
{
	unsigned int val;
	int ret;

	if (data->phase_valid && data->phase == phase)
		return 0;

	ret = regmap_clear_bits(data->regmap, AS7341_REG_ENABLE, AS7341_ENABLE_SP_EN);
	if (ret)
		return ret;
	ret = regmap_bulk_write(data->regmap, AS7341_REG_SMUX_RAM,
				as7341_smux_table(phase), AS7341_SMUX_BYTES);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, AS7341_REG_CFG6,
			   FIELD_PREP(AS7341_CFG6_SMUX_CMD, AS7341_SMUX_CMD_WRITE));
	if (ret)
		return ret;
	ret = regmap_set_bits(data->regmap, AS7341_REG_ENABLE, AS7341_ENABLE_SMUXEN);
	if (ret)
		return ret;
	/* SMUXEN clears itself once the matrix has been loaded */
	ret = regmap_read_poll_timeout(data->regmap, AS7341_REG_ENABLE, val,
				       !(val & AS7341_ENABLE_SMUXEN),
				       USEC_PER_MSEC, AS7341_SMUX_TIMEOUT_US);
	if (ret) {
		data->phase_valid = false;
		dev_err_ratelimited(data->dev, "SMUX command timed out\n");
		return ret;
	}
	data->phase = phase;
	data->phase_valid = true;
	return 0;
}

static int as7341_get_atime(struct as7341_data *data, unsigned int *atime)
{
	return regmap_read(data->regmap, AS7341_REG_ATIME, atime);
}

/*
 * Run one integration of the configured phase and read all six ADCs.
 * ASTATUS is read in the same burst, first: reading it latches the data
 * registers, so the six words come from one integration.
 */
static int as7341_measure(struct as7341_data *data, __le16 out[AS7341_NUM_ADC],
			  bool *saturated)
{
	u8 buf[1 + 2 * AS7341_NUM_ADC];
	unsigned int atime, status2;
	u32 timeout_us;
	int ret;

	ret = as7341_get_atime(data, &atime);
	if (ret)
		return ret;
	timeout_us = 2 * as7341_integration_us(atime, AS7341_ASTEP_DEFAULT) +
		     20 * USEC_PER_MSEC;

	ret = regmap_set_bits(data->regmap, AS7341_REG_ENABLE, AS7341_ENABLE_SP_EN);
	if (ret)
		return ret;
	ret = regmap_read_poll_timeout(data->regmap, AS7341_REG_STATUS2, status2,
				       status2 & AS7341_STATUS2_AVALID,
				       USEC_PER_MSEC, timeout_us);
	if (ret) {
		regmap_clear_bits(data->regmap, AS7341_REG_ENABLE, AS7341_ENABLE_SP_EN);
		return ret == -ETIMEDOUT ? -EIO : ret;
	}
	ret = regmap_bulk_read(data->regmap, AS7341_REG_ASTATUS, buf, sizeof(buf));
	/* threshold events need the measurement to keep running */
	if (!data->events_on)
		regmap_clear_bits(data->regmap, AS7341_REG_ENABLE, AS7341_ENABLE_SP_EN);
	if (ret)
		return ret;
	memcpy(out, &buf[1], sizeof(buf) - 1);
	*saturated = (buf[0] & AS7341_ASTATUS_ASAT) ||
		     (status2 & (AS7341_STATUS2_ASAT_DIG | AS7341_STATUS2_ASAT_ANA));
	/* a word at full scale is saturated whatever the flags say */
	for (unsigned int i = 0; i < AS7341_NUM_ADC; i++)
		if (le16_to_cpu(out[i]) >= as7341_saturation_count(atime, AS7341_ASTEP_DEFAULT))
			*saturated = true;
	if (*saturated)
		dev_warn_ratelimited(data->dev, "measurement saturated\n");
	return 0;
}

/* Copy one phase's six words to their places in the scan. */
static void as7341_scan_store(struct as7341_data *data, enum as7341_phase phase,
			      const __le16 words[AS7341_NUM_ADC])
{
	unsigned int first = phase == AS7341_PHASE_LO ? 0 : 4;

	memcpy(&data->scan.chan[first], words, 4 * sizeof(words[0]));
	/* Clear and NIR: the phase HI integration, the later of the two */
	if (phase == AS7341_PHASE_HI) {
		data->scan.chan[8] = words[4];
		data->scan.chan[9] = words[5];
	}
}

static int as7341_start(struct as7341_data *data, enum as7341_phase phase)
{
	int ret = as7341_smux_write(data, phase);

	if (ret)
		return ret;
	return regmap_set_bits(data->regmap, AS7341_REG_ENABLE, AS7341_ENABLE_SP_EN);
}

static int as7341_read_channel(struct as7341_data *data, unsigned int chan, int *val)
{
	__le16 words[AS7341_NUM_ADC];
	enum as7341_phase phase;
	unsigned int adc;
	bool saturated;
	int ret;

	guard(mutex)(&data->lock);
	ret = as7341_chan_map(chan, data->phase, &phase, &adc);
	if (ret)
		return ret;
	ret = as7341_smux_write(data, phase);
	if (ret)
		return ret;
	ret = as7341_measure(data, words, &saturated);
	if (ret)
		return ret;
	*val = le16_to_cpu(words[adc]);
	return IIO_VAL_INT;
}

static int as7341_get_gain_time(struct as7341_data *data, int *gain, int *time_us)
{
	unsigned int cfg1, atime;
	int ret;

	ret = regmap_read(data->regmap, AS7341_REG_CFG1, &cfg1);
	if (ret)
		return ret;
	ret = as7341_get_atime(data, &atime);
	if (ret)
		return ret;
	*gain = iio_gts_find_gain_by_sel(&data->gts, FIELD_GET(AS7341_CFG1_AGAIN, cfg1));
	*time_us = iio_gts_find_int_time_by_sel(&data->gts, atime);
	if (*gain < 0)
		return *gain;
	return *time_us < 0 ? *time_us : 0;
}

static int as7341_read_raw(struct iio_dev *indio_dev,
			   struct iio_chan_spec const *chan,
			   int *val, int *val2, long mask)
{
	struct as7341_data *data = iio_priv(indio_dev);
	int gain, time_us, ret;

	switch (mask) {
	case IIO_CHAN_INFO_RAW:
		if (!iio_device_claim_direct(indio_dev))
			return -EBUSY;
		ret = pm_runtime_resume_and_get(data->dev);
		if (!ret) {
			ret = as7341_read_channel(data, chan->address, val);
			pm_runtime_put_autosuspend(data->dev);
		}
		iio_device_release_direct(indio_dev);
		return ret;
	case IIO_CHAN_INFO_SCALE:
		scoped_guard(mutex, &data->lock)
			ret = as7341_get_gain_time(data, &gain, &time_us);
		if (ret)
			return ret;
		ret = iio_gts_get_scale(&data->gts, gain, time_us, val, val2);
		return ret ? ret : IIO_VAL_INT_PLUS_NANO;
	case IIO_CHAN_INFO_INT_TIME:
		scoped_guard(mutex, &data->lock)
			ret = as7341_get_gain_time(data, &gain, &time_us);
		if (ret)
			return ret;
		*val = 0;
		*val2 = time_us;
		return IIO_VAL_INT_PLUS_MICRO;
	default:
		return -EINVAL;
	}
}

static int as7341_set_scale(struct as7341_data *data, int val, int val2)
{
	unsigned int atime;
	int gain_sel, ret;

	ret = as7341_get_atime(data, &atime);
	if (ret)
		return ret;
	/* keep the integration time; change the gain only */
	ret = iio_gts_find_gain_sel_for_scale_using_time(&data->gts, atime, val, val2,
							 &gain_sel);
	if (ret)
		return -EINVAL;
	return regmap_update_bits(data->regmap, AS7341_REG_CFG1, AS7341_CFG1_AGAIN,
				  FIELD_PREP(AS7341_CFG1_AGAIN, gain_sel));
}

static int as7341_set_int_time(struct as7341_data *data, int val, int val2)
{
	int new_time = val * MICRO + val2;
	int gain, time_us, new_gain, sel, old_sel, time_sel, ret;

	if (!iio_gts_valid_time(&data->gts, new_time))
		return -EINVAL;
	ret = as7341_get_gain_time(data, &gain, &time_us);
	if (ret)
		return ret;
	/* keep the scale where a gain allows it, as the GTS helper defines */
	ret = iio_gts_find_new_gain_by_old_gain_time(&data->gts, gain, time_us,
						     new_time, &new_gain);
	if (new_gain < 0)
		return -EINVAL;
	if (ret) {
		bool in_range;

		new_gain = iio_find_closest_gain_low(&data->gts, new_gain, &in_range);
		if (new_gain < 0)
			new_gain = iio_gts_get_min_gain(&data->gts);
	}
	sel = iio_gts_find_sel_by_gain(&data->gts, new_gain);
	if (sel < 0)
		return sel;
	time_sel = iio_gts_find_sel_by_int_time(&data->gts, new_time);
	if (time_sel < 0)
		return time_sel;
	/* the selector of the current gain, to restore on a failed time write */
	old_sel = iio_gts_find_sel_by_gain(&data->gts, gain);
	ret = regmap_update_bits(data->regmap, AS7341_REG_CFG1, AS7341_CFG1_AGAIN,
				 FIELD_PREP(AS7341_CFG1_AGAIN, sel));
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, AS7341_REG_ATIME, time_sel);
	if (ret && old_sel >= 0)
		/* keep the scale: a failed time write must not leave the new gain
		 * paired with the old integration time */
		(void)regmap_update_bits(data->regmap, AS7341_REG_CFG1, AS7341_CFG1_AGAIN,
					 FIELD_PREP(AS7341_CFG1_AGAIN, old_sel));
	return ret;
}

static int as7341_write_raw(struct iio_dev *indio_dev,
			    struct iio_chan_spec const *chan,
			    int val, int val2, long mask)
{
	struct as7341_data *data = iio_priv(indio_dev);
	int ret;

	if (!iio_device_claim_direct(indio_dev))
		return -EBUSY;
	scoped_guard(mutex, &data->lock) {
		switch (mask) {
		case IIO_CHAN_INFO_SCALE:
			ret = as7341_set_scale(data, val, val2);
			break;
		case IIO_CHAN_INFO_INT_TIME:
			ret = val ? -EINVAL : as7341_set_int_time(data, val, val2);
			break;
		default:
			ret = -EINVAL;
		}
	}
	iio_device_release_direct(indio_dev);
	return ret;
}

static int as7341_write_raw_get_fmt(struct iio_dev *indio_dev,
				    struct iio_chan_spec const *chan, long mask)
{
	switch (mask) {
	case IIO_CHAN_INFO_SCALE:
		return IIO_VAL_INT_PLUS_NANO;
	case IIO_CHAN_INFO_INT_TIME:
		return IIO_VAL_INT_PLUS_MICRO;
	default:
		return -EINVAL;
	}
}

static int as7341_read_avail(struct iio_dev *indio_dev,
			     struct iio_chan_spec const *chan,
			     const int **vals, int *type, int *length, long mask)
{
	struct as7341_data *data = iio_priv(indio_dev);

	switch (mask) {
	case IIO_CHAN_INFO_INT_TIME:
		return iio_gts_avail_times(&data->gts, vals, type, length);
	case IIO_CHAN_INFO_SCALE:
		return iio_gts_all_avail_scales(&data->gts, vals, type, length);
	default:
		return -EINVAL;
	}
}

static int as7341_read_label(struct iio_dev *indio_dev,
			     struct iio_chan_spec const *chan, char *label)
{
	return sysfs_emit(label, "%s\n", as7341_labels[chan->address]);
}

/*
 * Trigger handler. With the device's own trigger the IRQ thread has already
 * filled both halves of the scan; with any other trigger (hrtimer, sysfs)
 * both phases are measured here, so the highest rate is then
 * 1 / (2 x integration time + SMUX overhead).
 */
static irqreturn_t as7341_trigger_handler(int irq, void *p)
{
	struct iio_poll_func *pf = p;
	struct iio_dev *indio_dev = pf->indio_dev;
	struct as7341_data *data = iio_priv(indio_dev);
	__le16 words[AS7341_NUM_ADC];
	bool own = iio_trigger_using_own(indio_dev);
	s64 ts = own ? iio_get_time_ns(indio_dev) : pf->timestamp;
	bool saturated;
	int ret;

	if (!own) {
		guard(mutex)(&data->lock);
		ret = as7341_smux_write(data, AS7341_PHASE_LO);
		if (!ret)
			ret = as7341_measure(data, words, &saturated);
		if (ret)
			goto done;
		as7341_scan_store(data, AS7341_PHASE_LO, words);
		ret = as7341_smux_write(data, AS7341_PHASE_HI);
		if (!ret)
			ret = as7341_measure(data, words, &saturated);
		if (ret)
			goto done;
		as7341_scan_store(data, AS7341_PHASE_HI, words);
	}
	iio_push_to_buffers_with_ts(indio_dev, &data->scan, sizeof(data->scan), ts);
done:
	iio_trigger_notify_done(indio_dev->trig);
	return IRQ_HANDLED;
}

/*
 * Data-ready interrupt in buffered mode. With APERS = 0 the device raises
 * its spectral interrupt at the end of every integration. After phase LO
 * the thread loads phase HI and restarts; after phase HI the scan is
 * complete, the trigger fires and phase LO starts again. INT is open drain
 * and level triggered, so the status is cleared before returning.
 */
static irqreturn_t as7341_irq_thread(int irq, void *priv)
{
	struct iio_dev *indio_dev = priv;
	struct as7341_data *data = iio_priv(indio_dev);
	u8 buf[1 + 2 * AS7341_NUM_ADC];
	__le16 words[AS7341_NUM_ADC];
	enum as7341_phase done_phase;
	unsigned int status;
	int ret;

	ret = regmap_read(data->regmap, AS7341_REG_STATUS, &status);
	if (ret || !status)
		return IRQ_NONE;
	regmap_write(data->regmap, AS7341_REG_STATUS, status);	/* write 1 to clear */

	if (!(status & AS7341_STATUS_AINT))
		return IRQ_HANDLED;

	if (READ_ONCE(data->events_on) && !READ_ONCE(data->own_running)) {
		unsigned int st3;
		s64 ts = iio_get_time_ns(indio_dev);

		if (regmap_read(data->regmap, AS7341_REG_STATUS3, &st3))
			return IRQ_HANDLED;
		if (st3 & AS7341_STATUS3_INT_SP_H)
			iio_push_event(indio_dev,
				       IIO_MOD_EVENT_CODE(IIO_INTENSITY, 0, IIO_MOD_LIGHT_CLEAR,
							  IIO_EV_TYPE_THRESH, IIO_EV_DIR_RISING),
				       ts);
		if (st3 & AS7341_STATUS3_INT_SP_L)
			iio_push_event(indio_dev,
				       IIO_MOD_EVENT_CODE(IIO_INTENSITY, 0, IIO_MOD_LIGHT_CLEAR,
							  IIO_EV_TYPE_THRESH, IIO_EV_DIR_FALLING),
				       ts);
		return IRQ_HANDLED;
	}

	if (!READ_ONCE(data->own_running))
		return IRQ_HANDLED;

	scoped_guard(mutex, &data->lock) {
		if (!data->own_running)
			return IRQ_HANDLED;
		ret = regmap_bulk_read(data->regmap, AS7341_REG_ASTATUS, buf, sizeof(buf));
		if (ret)
			return IRQ_HANDLED;
		done_phase = data->phase;
		memcpy(words, &buf[1], sizeof(words));
		as7341_scan_store(data, done_phase, words);
		if (done_phase == AS7341_PHASE_LO) {
			as7341_start(data, AS7341_PHASE_HI);
			return IRQ_HANDLED;
		}
	}
	iio_trigger_poll_nested(data->trig);
	scoped_guard(mutex, &data->lock)
		if (data->own_running)
			as7341_start(data, AS7341_PHASE_LO);
	return IRQ_HANDLED;
}

static int as7341_buffer_preenable(struct iio_dev *indio_dev)
{
	struct as7341_data *data = iio_priv(indio_dev);

	return pm_runtime_resume_and_get(data->dev);
}

static int as7341_buffer_postdisable(struct iio_dev *indio_dev)
{
	struct as7341_data *data = iio_priv(indio_dev);

	pm_runtime_put_autosuspend(data->dev);
	return 0;
}

static int as7341_buffer_postenable(struct iio_dev *indio_dev)
{
	struct as7341_data *data = iio_priv(indio_dev);
	int ret;

	if (!iio_trigger_using_own(indio_dev))
		return 0;

	guard(mutex)(&data->lock);
	/* the data-ready interrupt and the threshold interrupt are one line */
	if (data->events_on)
		return -EBUSY;
	/* APERS = 0: an interrupt at the end of every integration */
	ret = regmap_update_bits(data->regmap, AS7341_REG_PERS, AS7341_PERS_APERS, 0);
	if (ret)
		return ret;
	ret = regmap_set_bits(data->regmap, AS7341_REG_INTENAB, AS7341_INTENAB_SP_IEN);
	if (ret)
		return ret;
	data->own_running = true;
	ret = as7341_start(data, AS7341_PHASE_LO);
	if (ret)
		data->own_running = false;
	return ret;
}

static int as7341_buffer_predisable(struct iio_dev *indio_dev)
{
	struct as7341_data *data = iio_priv(indio_dev);
	int ret;

	if (!iio_trigger_using_own(indio_dev))
		return 0;

	guard(mutex)(&data->lock);
	data->own_running = false;
	ret = regmap_clear_bits(data->regmap, AS7341_REG_ENABLE, AS7341_ENABLE_SP_EN);
	if (ret)
		return ret;
	ret = regmap_update_bits(data->regmap, AS7341_REG_PERS, AS7341_PERS_APERS,
				 data->apers);
	if (ret)
		return ret;
	return regmap_clear_bits(data->regmap, AS7341_REG_INTENAB, AS7341_INTENAB_SP_IEN);
}

static int as7341_read_event_value(struct iio_dev *indio_dev,
				   const struct iio_chan_spec *chan,
				   enum iio_event_type type, enum iio_event_direction dir,
				   enum iio_event_info info, int *val, int *val2)
{
	struct as7341_data *data = iio_priv(indio_dev);
	unsigned int atime;
	__le16 th;
	u32 period_us;
	int ret;

	guard(mutex)(&data->lock);
	switch (info) {
	case IIO_EV_INFO_VALUE:
		ret = regmap_bulk_read(data->regmap, dir == IIO_EV_DIR_RISING ?
				       AS7341_REG_SP_TH_H : AS7341_REG_SP_TH_L, &th, sizeof(th));
		if (ret)
			return ret;
		*val = le16_to_cpu(th);
		return IIO_VAL_INT;
	case IIO_EV_INFO_PERIOD:
		ret = as7341_get_atime(data, &atime);
		if (ret)
			return ret;
		period_us = as7341_apers_count[data->apers] *
			    as7341_integration_us(atime, AS7341_ASTEP_DEFAULT);
		*val = period_us / MICRO;
		*val2 = period_us % MICRO;
		return IIO_VAL_INT_PLUS_MICRO;
	default:
		return -EINVAL;
	}
}

static int as7341_write_event_value(struct iio_dev *indio_dev,
				    const struct iio_chan_spec *chan,
				    enum iio_event_type type, enum iio_event_direction dir,
				    enum iio_event_info info, int val, int val2)
{
	struct as7341_data *data = iio_priv(indio_dev);
	unsigned int atime, i;
	u64 want_us, t_us;
	__le16 th;
	int ret;

	guard(mutex)(&data->lock);
	switch (info) {
	case IIO_EV_INFO_VALUE:
		if (val < 0 || val > U16_MAX)
			return -EINVAL;
		th = cpu_to_le16(val);
		return regmap_bulk_write(data->regmap, dir == IIO_EV_DIR_RISING ?
					 AS7341_REG_SP_TH_H : AS7341_REG_SP_TH_L, &th, sizeof(th));
	case IIO_EV_INFO_PERIOD:
		if (val < 0 || val2 < 0)
			return -EINVAL;
		ret = as7341_get_atime(data, &atime);
		if (ret)
			return ret;
		want_us = (u64)val * MICRO + val2;
		t_us = as7341_integration_us(atime, AS7341_ASTEP_DEFAULT);
		/* the shortest persistence that covers the requested period */
		for (i = 1; i < ARRAY_SIZE(as7341_apers_count) - 1; i++)
			if (as7341_apers_count[i] * t_us >= want_us)
				break;
		data->apers = i;
		/* While the own trigger runs APERS must stay 0 (predisable
		 * restores data->apers when the buffer stops), so store the new
		 * value but do not touch the register. */
		if (data->own_running)
			return 0;
		return regmap_update_bits(data->regmap, AS7341_REG_PERS, AS7341_PERS_APERS, i);
	default:
		return -EINVAL;
	}
}

static int as7341_read_event_config(struct iio_dev *indio_dev,
				    const struct iio_chan_spec *chan,
				    enum iio_event_type type, enum iio_event_direction dir)
{
	struct as7341_data *data = iio_priv(indio_dev);

	return READ_ONCE(data->events_on);
}

static int as7341_write_event_config(struct iio_dev *indio_dev,
				     const struct iio_chan_spec *chan,
				     enum iio_event_type type, enum iio_event_direction dir,
				     bool state)
{
	struct as7341_data *data = iio_priv(indio_dev);
	int ret;

	if (!data->trig)
		return -EOPNOTSUPP;	/* no interrupt described */
	guard(mutex)(&data->lock);
	if (data->own_running)
		return -EBUSY;
	if (state == data->events_on)
		return 0;
	if (state) {
		ret = pm_runtime_resume_and_get(data->dev);
		if (ret)
			return ret;
		ret = regmap_update_bits(data->regmap, AS7341_REG_CFG12, AS7341_CFG12_SP_TH_CH,
					 AS7341_TH_ADC);
		if (ret)
			goto err_put;
		ret = regmap_update_bits(data->regmap, AS7341_REG_PERS, AS7341_PERS_APERS,
					 data->apers);
		if (ret)
			goto err_put;
		ret = regmap_set_bits(data->regmap, AS7341_REG_INTENAB, AS7341_INTENAB_SP_IEN);
		if (ret)
			goto err_put;
		data->events_on = true;
		/* Clear is in both phases, so the current phase will do */
		ret = as7341_start(data, data->phase_valid ? data->phase : AS7341_PHASE_LO);
		if (ret) {
			data->events_on = false;
			goto err_put;
		}
		return 0;	/* the reference is kept while events are on */
	}
	data->events_on = false;
	ret = regmap_clear_bits(data->regmap, AS7341_REG_ENABLE, AS7341_ENABLE_SP_EN);
	if (!ret)
		ret = regmap_clear_bits(data->regmap, AS7341_REG_INTENAB, AS7341_INTENAB_SP_IEN);
err_put:
	pm_runtime_put_autosuspend(data->dev);
	return ret;
}

static const struct iio_buffer_setup_ops as7341_buffer_ops = {
	.preenable = as7341_buffer_preenable,
	.postenable = as7341_buffer_postenable,
	.predisable = as7341_buffer_predisable,
	.postdisable = as7341_buffer_postdisable,
};

static const struct iio_trigger_ops as7341_trigger_ops = {
	.validate_device = iio_trigger_validate_own_device,
};

static const struct iio_info as7341_info = {
	.read_raw = as7341_read_raw,
	.write_raw = as7341_write_raw,
	.write_raw_get_fmt = as7341_write_raw_get_fmt,
	.read_avail = as7341_read_avail,
	.read_label = as7341_read_label,
	.read_event_value = as7341_read_event_value,
	.write_event_value = as7341_write_event_value,
	.read_event_config = as7341_read_event_config,
	.write_event_config = as7341_write_event_config,
};

/* Register map: bank 1 (0x60 to 0x74) is never used, so it is excluded. */
static const struct regmap_range as7341_readable_ranges[] = {
	regmap_reg_range(AS7341_REG_ENABLE, 0x87),
	regmap_reg_range(0x90, 0xA0),
	regmap_reg_range(AS7341_REG_STATUS2, 0xA7),
	regmap_reg_range(AS7341_REG_CFG0, AS7341_REG_CFG1),
	regmap_reg_range(0xAC, 0xAC),
	regmap_reg_range(AS7341_REG_CFG6, AS7341_REG_CFG6),
	regmap_reg_range(0xB1, 0xB3),
	regmap_reg_range(0xB5, 0xB5),
	regmap_reg_range(0xBD, 0xBE),
	regmap_reg_range(AS7341_REG_ASTEP_L, 0xCB),
	regmap_reg_range(0xCF, 0xCF),
	regmap_reg_range(0xD6, 0xD8),
	regmap_reg_range(0xDA, 0xDB),
	regmap_reg_range(0xF9, 0xFA),
	regmap_reg_range(0xFC, AS7341_REG_FDATA_H),
};

static const struct regmap_range as7341_writeable_ranges[] = {
	regmap_reg_range(AS7341_REG_SMUX_RAM, AS7341_REG_SMUX_RAM + AS7341_SMUX_BYTES - 1),
	regmap_reg_range(AS7341_REG_ENABLE, 0x87),
	regmap_reg_range(AS7341_REG_STATUS, AS7341_REG_STATUS),
	regmap_reg_range(AS7341_REG_CFG0, AS7341_REG_CFG1),
	regmap_reg_range(0xAC, 0xAC),
	regmap_reg_range(AS7341_REG_CFG6, AS7341_REG_CFG6),
	regmap_reg_range(0xB1, 0xB3),
	regmap_reg_range(0xB5, 0xB5),
	regmap_reg_range(0xBD, 0xBE),
	regmap_reg_range(AS7341_REG_ASTEP_L, 0xCB),
	regmap_reg_range(0xCF, 0xCF),
	regmap_reg_range(0xD6, 0xD8),
	regmap_reg_range(0xDA, 0xDA),
	regmap_reg_range(0xF9, 0xFA),
	regmap_reg_range(0xFC, 0xFC),
};

static const struct regmap_range as7341_volatile_ranges[] = {
	/* SMUX RAM is write-only and uncached */
	regmap_reg_range(AS7341_REG_SMUX_RAM, AS7341_REG_SMUX_RAM + AS7341_SMUX_BYTES - 1),
	/* ENABLE: SMUXEN clears itself, never cache it */
	regmap_reg_range(AS7341_REG_ENABLE, AS7341_REG_ENABLE),
	regmap_reg_range(AS7341_REG_STATUS, 0xA0),
	regmap_reg_range(AS7341_REG_STATUS2, 0xA7),
	regmap_reg_range(AS7341_REG_CFG6, AS7341_REG_CFG6),
	regmap_reg_range(0xDB, 0xDB),
	regmap_reg_range(0xFA, 0xFA),
	regmap_reg_range(0xFD, AS7341_REG_FDATA_H),
};

static const struct regmap_range as7341_precious_ranges[] = {
	/* FIFO data pops on read */
	regmap_reg_range(0xFE, AS7341_REG_FDATA_H),
};

static const struct regmap_access_table as7341_readable_table = {
	.yes_ranges = as7341_readable_ranges,
	.n_yes_ranges = ARRAY_SIZE(as7341_readable_ranges),
};

static const struct regmap_access_table as7341_writeable_table = {
	.yes_ranges = as7341_writeable_ranges,
	.n_yes_ranges = ARRAY_SIZE(as7341_writeable_ranges),
};

static const struct regmap_access_table as7341_volatile_table = {
	.yes_ranges = as7341_volatile_ranges,
	.n_yes_ranges = ARRAY_SIZE(as7341_volatile_ranges),
};

static const struct regmap_access_table as7341_precious_table = {
	.yes_ranges = as7341_precious_ranges,
	.n_yes_ranges = ARRAY_SIZE(as7341_precious_ranges),
};

static const struct regmap_config as7341_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = AS7341_REG_FDATA_H,
	.cache_type = REGCACHE_MAPLE,
	.rd_table = &as7341_readable_table,
	.wr_table = &as7341_writeable_table,
	.volatile_table = &as7341_volatile_table,
	.precious_table = &as7341_precious_table,
};

static int as7341_chip_init(struct as7341_data *data)
{
	int ret;

	ret = regmap_write(data->regmap, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, AS7341_REG_ATIME, AS7341_ATIME_DEFAULT);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, AS7341_REG_ASTEP_L, AS7341_ASTEP_DEFAULT & 0xff);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, AS7341_REG_ASTEP_L + 1, AS7341_ASTEP_DEFAULT >> 8);
	if (ret)
		return ret;
	ret = regmap_write(data->regmap, AS7341_REG_CFG1,
			   FIELD_PREP(AS7341_CFG1_AGAIN, AS7341_AGAIN_DEFAULT));
	if (ret)
		return ret;
	data->apers = 2;	/* two integrations out of range */
	return regmap_update_bits(data->regmap, AS7341_REG_PERS, AS7341_PERS_APERS,
				  data->apers);
}

static int as7341_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct as7341_data *data;
	struct iio_dev *indio_dev;
	unsigned int id;
	int ret;

	indio_dev = devm_iio_device_alloc(dev, sizeof(*data));
	if (!indio_dev)
		return -ENOMEM;
	data = iio_priv(indio_dev);
	data->dev = dev;

	ret = devm_mutex_init(dev, &data->lock);
	if (ret)
		return ret;

	ret = devm_regulator_get_enable(dev, "vdd");
	if (ret)
		return dev_err_probe(dev, ret, "failed to enable vdd supply\n");

	data->regmap = devm_regmap_init_i2c(client, &as7341_regmap_config);
	if (IS_ERR(data->regmap))
		return dev_err_probe(dev, PTR_ERR(data->regmap), "regmap init failed\n");

	ret = regmap_read(data->regmap, AS7341_REG_ID, &id);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read ID\n");
	if (FIELD_GET(AS7341_ID_MASK, id) != AS7341_ID)
		return dev_err_probe(dev, -ENODEV, "unexpected ID 0x%02x\n", id);

	ret = devm_iio_init_iio_gts(dev, 1, 0, as7341_gains, ARRAY_SIZE(as7341_gains),
				    as7341_itimes, ARRAY_SIZE(as7341_itimes), &data->gts);
	if (ret)
		return dev_err_probe(dev, ret, "GTS init failed\n");

	ret = as7341_chip_init(data);
	if (ret)
		return dev_err_probe(dev, ret, "failed to configure the device\n");

	i2c_set_clientdata(client, indio_dev);
	/* the device is powered now; let runtime PM turn it off when idle */
	pm_runtime_set_active(dev);
	pm_runtime_get_noresume(dev);
	pm_runtime_set_autosuspend_delay(dev, AS7341_AUTOSUSPEND_MS);
	pm_runtime_use_autosuspend(dev);
	ret = devm_pm_runtime_enable(dev);
	if (ret) {
		dev_err_probe(dev, ret, "runtime PM\n");
		goto err_put;
	}

	indio_dev->name = "as7341";
	indio_dev->info = &as7341_info;
	indio_dev->modes = INDIO_DIRECT_MODE;
	indio_dev->channels = as7341_channels;
	indio_dev->num_channels = ARRAY_SIZE(as7341_channels);
	indio_dev->available_scan_masks = as7341_scan_masks;

	ret = devm_iio_triggered_buffer_setup(dev, indio_dev, iio_pollfunc_store_time,
					      as7341_trigger_handler, &as7341_buffer_ops);
	if (ret) {
		dev_err_probe(dev, ret, "triggered buffer setup failed\n");
		goto err_put;
	}

	if (client->irq > 0) {
		data->trig = devm_iio_trigger_alloc(dev, "%s-dev%d", indio_dev->name,
						    iio_device_id(indio_dev));
		if (!data->trig) {
			ret = -ENOMEM;
			goto err_put;
		}
		data->trig->ops = &as7341_trigger_ops;
		iio_trigger_set_drvdata(data->trig, indio_dev);
		ret = devm_iio_trigger_register(dev, data->trig);
		if (ret) {
			dev_err_probe(dev, ret, "trigger registration failed\n");
			goto err_put;
		}
		indio_dev->trig = iio_trigger_get(data->trig);

		/* INT is open drain and level triggered (see the binding) */
		ret = devm_request_threaded_irq(dev, client->irq, NULL, as7341_irq_thread,
						IRQF_ONESHOT, dev_name(dev), indio_dev);
		if (ret) {
			dev_err_probe(dev, ret, "failed to request irq\n");
			goto err_put;
		}
	}

	ret = devm_iio_device_register(dev, indio_dev);
	pm_runtime_put_autosuspend(dev);
	return ret;

err_put:
	/* release the runtime PM reference taken above on every error path */
	pm_runtime_put_noidle(dev);
	return ret;
}

static int as7341_runtime_suspend(struct device *dev)
{
	struct as7341_data *data = iio_priv(dev_get_drvdata(dev));
	int ret;

	ret = regmap_write(data->regmap, AS7341_REG_ENABLE, 0);	/* PON off */
	if (ret)
		return ret;
	regcache_cache_only(data->regmap, true);
	regcache_mark_dirty(data->regmap);
	data->phase_valid = false;	/* SMUX state is lost with PON */
	return 0;
}

static int as7341_runtime_resume(struct device *dev)
{
	struct as7341_data *data = iio_priv(dev_get_drvdata(dev));
	int ret;

	regcache_cache_only(data->regmap, false);
	ret = regmap_write(data->regmap, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
	if (ret)
		return ret;
	fsleep(200);	/* oscillator start-up after PON */
	/* restore gain, time, thresholds and persistence from the cache */
	return regcache_sync(data->regmap);
}

static DEFINE_RUNTIME_DEV_PM_OPS(as7341_pm_ops, as7341_runtime_suspend,
				 as7341_runtime_resume, NULL);

static const struct of_device_id as7341_of_match[] = {
	{ .compatible = "ams,as7341" },
	{ }
};
MODULE_DEVICE_TABLE(of, as7341_of_match);

static const struct i2c_device_id as7341_id[] = {
	{ "as7341" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, as7341_id);

static struct i2c_driver as7341_driver = {
	.driver = {
		.name = "as7341",
		.of_match_table = as7341_of_match,
		.pm = pm_ptr(&as7341_pm_ops),
	},
	.probe = as7341_probe,
	.id_table = as7341_id,
};
module_i2c_driver(as7341_driver);

MODULE_AUTHOR("Sameera Khatoon <sameerakhatoon05@gmail.com>");
MODULE_DESCRIPTION("ams AS7341 spectral sensor driver");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("IIO_GTS_HELPER");
