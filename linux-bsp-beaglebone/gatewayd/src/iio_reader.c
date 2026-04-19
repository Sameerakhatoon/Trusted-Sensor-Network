/* SPDX-License-Identifier: Apache-2.0 */
#include "iio_reader.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* include/uapi/linux/iio/events.h and types.h, stable ABI */
#define GW_IIO_GET_EVENT_FD_IOCTL _IOR('i', 0x90, int)
#define GW_IIO_EV_TYPE(id) (((id) >> 56) & 0xff)
#define GW_IIO_EV_DIR(id) (((id) >> 48) & 0x7f)
#define GW_IIO_EV_CHAN_TYPE(id) (((id) >> 32) & 0xff)
#define GW_IIO_EV_TYPE_THRESH 0
#define GW_IIO_EV_DIR_RISING 1
#define GW_IIO_EV_DIR_FALLING 2
#define GW_IIO_INTENSITY 7   /* enum iio_chan_type, uapi/linux/iio/types.h */

/* snprintf that reports truncation instead of silently cutting a path */
static int pathf(char *dst, size_t cap, const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));
static int pathf(char *dst, size_t cap, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(dst, cap, fmt, ap);
	va_end(ap);
	return (n < 0 || (size_t)n >= cap) ? -ENAMETOOLONG : 0;
}

static int read_file(const char *path, char *buf, size_t cap)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n;

	if (fd < 0)
		return -errno;
	n = read(fd, buf, cap - 1);
	close(fd);
	if (n < 0)
		return -errno;
	buf[n] = '\0';
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
		buf[--n] = '\0';
	return (int)n;
}

static int write_file(const char *path, const char *val)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	ssize_t n;

	if (fd < 0)
		return -errno;
	n = write(fd, val, strlen(val));
	close(fd);
	return n < 0 ? -errno : 0;
}

int iio_parse_type(const char *s, struct iio_chan *c)
{
	char endian[3] = { 0 }, sign = 0;
	unsigned int bits, storage, shift = 0;

	/* "le:s16/16>>0"; the ">>" part may be absent, a "Xrepeat" part is not
	 * supported here */
	if (sscanf(s, "%2[bl]e:%c%u/%u>>%u", endian, &sign, &bits, &storage, &shift) < 4)
		return -EINVAL;
	if ((sign != 's' && sign != 'u') || bits == 0 || bits > storage ||
	    (storage != 8 && storage != 16 && storage != 32 && storage != 64) || shift >= storage)
		return -EINVAL;
	c->big_endian = endian[0] == 'b';
	c->is_signed = sign == 's';
	c->bits = bits;
	c->storage = storage;
	c->shift = shift;
	return 0;
}

int iio_find(struct iio_reader *r, const char *sysfs_root, const char *dev_root,
	     const char *name)
{
	char dir[256], path[512], buf[64];
	struct dirent *de;
	DIR *d;

	memset(r, 0, sizeof(*r));
	r->fd = -1;
	r->event_fd = -1;
	if (pathf(dir, sizeof(dir), "%s/bus/iio/devices", sysfs_root) < 0)
		return -ENAMETOOLONG;
	d = opendir(dir);
	if (!d)
		return -errno;
	while ((de = readdir(d)) != NULL) {
		if (strncmp(de->d_name, "iio:device", 10) != 0)
			continue;
		if (pathf(path, sizeof(path), "%s/%s/name", dir, de->d_name) < 0)
			continue;
		if (read_file(path, buf, sizeof(buf)) > 0 && strcmp(buf, name) == 0) {
			int e = pathf(r->dev_dir, sizeof(r->dev_dir), "%s/%s", dir, de->d_name);

			if (e == 0)
				e = pathf(r->dev_node, sizeof(r->dev_node), "%s/%s", dev_root,
					  de->d_name);
			closedir(d);
			return e;
		}
	}
	closedir(d);
	return -ENODEV;
}

static int cmp_index(const void *a, const void *b)
{
	return ((const struct iio_chan *)a)->index - ((const struct iio_chan *)b)->index;
}

int iio_load_layout(struct iio_reader *r)
{
	char dir[300], path[600], buf[64];
	struct dirent *de;
	DIR *d;
	unsigned int off = 0, maxsz = 1;

	if (pathf(dir, sizeof(dir), "%s/scan_elements", r->dev_dir) < 0)
		return -ENAMETOOLONG;
	d = opendir(dir);
	if (!d)
		return -errno;
	r->n_ch = 0;
	while ((de = readdir(d)) != NULL && r->n_ch < IIO_MAX_CH) {
		size_t l = strlen(de->d_name);
		struct iio_chan *c = &r->ch[r->n_ch];

		if (l < 6 || strcmp(de->d_name + l - 6, "_index") != 0)
			continue;
		if (pathf(c->name, sizeof(c->name), "%.*s", (int)(l - 6), de->d_name) < 0 ||
		    pathf(path, sizeof(path), "%s/%s", dir, de->d_name) < 0 ||
		    read_file(path, buf, sizeof(buf)) <= 0)
			continue;
		c->index = atoi(buf);
		if (pathf(path, sizeof(path), "%s/%s_type", dir, c->name) < 0 ||
		    read_file(path, buf, sizeof(buf)) <= 0 || iio_parse_type(buf, c) < 0)
			continue;
		r->n_ch++;
	}
	closedir(d);
	if (r->n_ch == 0)
		return -ENODATA;
	qsort(r->ch, r->n_ch, sizeof(r->ch[0]), cmp_index);
	/* each element naturally aligned to its own storage size */
	for (unsigned int i = 0; i < r->n_ch; i++) {
		unsigned int sz = r->ch[i].storage / 8;

		off = (off + sz - 1) / sz * sz;
		r->ch[i].offset = off;
		off += sz;
		if (sz > maxsz)
			maxsz = sz;
	}
	r->scan_bytes = (off + maxsz - 1) / maxsz * maxsz;
	return r->scan_bytes <= sizeof(r->scan) ? 0 : -E2BIG;
}

int iio_start(struct iio_reader *r, const char *trigger)
{
	char path[600], val[8];
	int efd;

	/* Under systemd, gw-iio-setup.service (root) configures the buffer and
	 * gatewayd only reads sysfs (ProtectKernelTunables=yes). If the buffer
	 * is already enabled, leave the configuration alone. */
	if (pathf(path, sizeof(path), "%s/buffer/enable", r->dev_dir) == 0 &&
	    read_file(path, val, sizeof(val)) > 0 && strcmp(val, "1") == 0)
		goto open_dev;

	for (unsigned int i = 0; i < r->n_ch; i++) {
		if (pathf(path, sizeof(path), "%s/scan_elements/%s_en", r->dev_dir,
			  r->ch[i].name) < 0 || write_file(path, "1") < 0)
			return -EIO;
	}
	if (trigger) {
		if (pathf(path, sizeof(path), "%s/trigger/current_trigger", r->dev_dir) == 0)
			(void)write_file(path, trigger);
	}
	if (pathf(path, sizeof(path), "%s/buffer/length", r->dev_dir) == 0)
		(void)write_file(path, "64");
	if (pathf(path, sizeof(path), "%s/buffer/enable", r->dev_dir) < 0 ||
	    write_file(path, "1") < 0)
		return -EIO;
open_dev:
	r->fd = open(r->dev_node, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (r->fd < 0)
		return -errno;
	if (ioctl(r->fd, GW_IIO_GET_EVENT_FD_IOCTL, &efd) == 0) {
		r->event_fd = efd;
		(void)fcntl(efd, F_SETFL, O_NONBLOCK);
	}
	return 0;
}

void iio_stop(struct iio_reader *r)
{
	char path[600];

	if (r->event_fd >= 0)
		close(r->event_fd);
	if (r->fd >= 0)
		close(r->fd);
	r->fd = r->event_fd = -1;
	if (r->dev_dir[0]) {
		if (pathf(path, sizeof(path), "%s/buffer/enable", r->dev_dir) == 0)
			(void)write_file(path, "0");
	}
}

static uint64_t rd(const uint8_t *p, unsigned int bytes, bool be)
{
	uint64_t v = 0;

	for (unsigned int i = 0; i < bytes; i++)
		v |= (uint64_t)p[be ? bytes - 1 - i : i] << (8 * i);
	return v;
}

static void decode_scan(struct iio_reader *r)
{
	for (unsigned int i = 0; i < r->n_ch; i++) {
		const struct iio_chan *c = &r->ch[i];
		uint64_t v = rd(&r->scan[c->offset], c->storage / 8, c->big_endian) >> c->shift;

		if (c->bits < 64)
			v &= (UINT64_C(1) << c->bits) - 1;
		if (c->is_signed && c->bits < 64 && (v >> (c->bits - 1)) & 1)
			v |= ~((UINT64_C(1) << c->bits) - 1);
		if (strcmp(c->name, "in_timestamp") == 0)
			r->latest_ts = v;
		r->latest[i] = c->is_signed ? (double)(int64_t)v : (double)v;
	}
	r->have_scan = true;
	r->scans++;
}

int iio_feed(struct iio_reader *r, const uint8_t *buf, size_t n)
{
	int done = 0;

	if (r->scan_bytes == 0)
		return 0;
	while (n > 0) {
		size_t take = r->scan_bytes - r->scan_fill;

		if (take > n)
			take = n;
		memcpy(&r->scan[r->scan_fill], buf, take);
		r->scan_fill += take;
		buf += take;
		n -= take;
		if (r->scan_fill == r->scan_bytes) {
			decode_scan(r);
			r->scan_fill = 0;
			done++;
		}
	}
	return done;
}

bool iio_event_is_threshold(const uint8_t ev[16], bool *rising)
{
	uint64_t id = rd(ev, 8, false);

	if (GW_IIO_EV_TYPE(id) != GW_IIO_EV_TYPE_THRESH ||
	    GW_IIO_EV_CHAN_TYPE(id) != GW_IIO_INTENSITY)
		return false;
	*rising = GW_IIO_EV_DIR(id) == GW_IIO_EV_DIR_RISING;
	return true;
}
