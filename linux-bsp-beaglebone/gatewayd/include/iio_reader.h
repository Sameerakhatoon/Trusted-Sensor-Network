/* SPDX-License-Identifier: Apache-2.0 */
/*
 * AS7341 reader (GW-TEL-07): finds the IIO device by name, enables every
 * channel of its triggered buffer plus the timestamp, reads scans from
 * /dev/iio:deviceN (non-blocking, in the event loop), and keeps the latest
 * scan so one spectral sample per second can be stored. Threshold events
 * on the Clear channel arrive on the IIO event fd and become "tamper"
 * events (light inside a closed enclosure).
 *
 * The scan layout is read from scan_elements/ (index and "le:u16/16>>0"
 * type strings), never assumed, so the reader follows the driver's ABI.
 * sysfs and /dev roots are parameters so host tests can use a fake tree.
 */
#ifndef GW_IIO_READER_H
#define GW_IIO_READER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IIO_MAX_CH 16

struct iio_chan {
	char name[48];          /* in_intensity0 ... in_timestamp */
	int index;
	bool is_signed;
	bool big_endian;
	unsigned int bits;      /* realbits */
	unsigned int storage;   /* storagebits */
	unsigned int shift;
	unsigned int offset;    /* byte offset in the scan */
};

struct iio_reader {
	char dev_dir[256];      /* <sysfs>/bus/iio/devices/iio:deviceN */
	char dev_node[128];     /* <dev>/iio:deviceN */
	int fd;
	int event_fd;
	struct iio_chan ch[IIO_MAX_CH];
	unsigned int n_ch;
	unsigned int scan_bytes;
	uint8_t scan[256];
	size_t scan_fill;
	double latest[IIO_MAX_CH];
	uint64_t latest_ts;
	bool have_scan;
	uint64_t scans;
	uint64_t events;
	uint64_t tamper_events;
};

/* Parse a scan_elements type string such as "le:u16/16>>0". */
int iio_parse_type(const char *s, struct iio_chan *c);

/* Find a device whose name file reads `name`; fills dev_dir and dev_node. */
int iio_find(struct iio_reader *r, const char *sysfs_root, const char *dev_root,
	     const char *name);
/* Read scan_elements and compute offsets (natural alignment, as the IIO core
 * lays out scans). */
int iio_load_layout(struct iio_reader *r);
/* Enable channels, select the device's own trigger if it has one, size the
 * buffer and enable it; open the char device and the event fd. */
int iio_start(struct iio_reader *r, const char *trigger);
void iio_stop(struct iio_reader *r);

/* Feed raw bytes as read from the char device; complete scans update latest.
 * Returns the number of complete scans. */
int iio_feed(struct iio_reader *r, const uint8_t *buf, size_t n);

/* Decode one IIO event (struct iio_event_data, 16 bytes). Returns true for a
 * threshold event on an intensity channel (Clear is the modified channel
 * the driver exposes events on). *rising tells the direction. */
bool iio_event_is_threshold(const uint8_t ev[16], bool *rising);

#endif /* GW_IIO_READER_H */
