/* SPDX-License-Identifier: Apache-2.0 */
#include "config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void config_defaults(struct gw_config *c)
{
	memset(c, 0, sizeof(*c));
	snprintf(c->can_if, sizeof(c->can_if), "can0");
	snprintf(c->db_path, sizeof(c->db_path), "/data/gatewayd/telemetry.db");
	snprintf(c->ctl_path, sizeof(c->ctl_path), "/run/gatewayd/ctl");
	snprintf(c->admin_group, sizeof(c->admin_group), "gwadmin");
	snprintf(c->node_keys, sizeof(c->node_keys), "/etc/gatewayd/node-keys");
	snprintf(c->iio_name, sizeof(c->iio_name), "as7341");
	snprintf(c->sysfs_root, sizeof(c->sysfs_root), "/sys");
	snprintf(c->dev_root, sizeof(c->dev_root), "/dev");
	c->ring_samples = 60u * 600u; /* 60 s at 600 samples/s */
	c->max_rows = 5000000u;
	c->store_unwritable_s = 60;
	c->node_board_rev = 1; /* STM32F407G-DISC1 rev, see docs/uds-tester.md */
	c->node_flash_kb = 1024;
	c->confirm_timeout_s = 150; /* trial deadline 120 s + 30 s */
	c->send_heartbeat = true;
	c->uplink.port = 8883;
}

static char *trim(char *s)
{
	char *e;

	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
		*--e = '\0';
	return s;
}

static int set_str(char *field, size_t cap, const char *val)
{
	size_t n = strlen(val);

	if (n >= cap)
		return -1;
	memcpy(field, val, n + 1);
	return 0;
}

static int set_num(unsigned long long *out, const char *val, unsigned long long max)
{
	char *end;
	unsigned long long x;

	errno = 0;
	x = strtoull(val, &end, 0);
	if (*val == '\0' || *end != '\0' || errno != 0 || x > max)
		return -1;
	*out = x;
	return 0;
}

static int set_bool(bool *out, const char *val)
{
	if (strcmp(val, "1") == 0 || strcmp(val, "yes") == 0 || strcmp(val, "true") == 0)
		*out = true;
	else if (strcmp(val, "0") == 0 || strcmp(val, "no") == 0 || strcmp(val, "false") == 0)
		*out = false;
	else
		return -1;
	return 0;
}

#define STR(k, field)                                                                              \
	do {                                                                                       \
		if (strcmp(key, k) == 0)                                                           \
			return set_str(field, sizeof(field), val);                                 \
	} while (0)
#define NUM(k, field, max)                                                                         \
	do {                                                                                       \
		if (strcmp(key, k) == 0) {                                                         \
			unsigned long long x_;                                                     \
			if (set_num(&x_, val, (max)) < 0)                                          \
				return -1;                                                         \
			field = (__typeof__(field))x_;                                             \
			return 0;                                                                  \
		}                                                                                  \
	} while (0)
#define BOOL(k, field)                                                                             \
	do {                                                                                       \
		if (strcmp(key, k) == 0)                                                           \
			return set_bool(&(field), val);                                            \
	} while (0)

static int set(struct gw_config *c, const char *key, const char *val)
{
	STR("can_if", c->can_if);
	STR("db", c->db_path);
	STR("ctl", c->ctl_path);
	STR("admin_group", c->admin_group);
	STR("node_keys", c->node_keys);
	STR("iio_name", c->iio_name);
	STR("iio_trigger", c->iio_trigger);
	STR("sysfs_root", c->sysfs_root);
	STR("dev_root", c->dev_root);
	NUM("ring_samples", c->ring_samples, 10000000u);
	NUM("max_rows", c->max_rows, UINT64_MAX);
	NUM("store_unwritable_s", c->store_unwritable_s, 86400u);
	NUM("node_board_rev", c->node_board_rev, 0xFFFFu);
	NUM("node_flash_kb", c->node_flash_kb, 0xFFFFu);
	BOOL("production_keys", c->production_keys);
	NUM("confirm_timeout_s", c->confirm_timeout_s, 3600u);
	NUM("uds_p2_min_ms", c->uds_p2_min_ms, 60000u);
	BOOL("send_heartbeat", c->send_heartbeat);
	BOOL("mqtt", c->uplink.enabled);
	STR("mqtt_host", c->uplink.host);
	NUM("mqtt_port", c->uplink.port, 65535u);
	STR("mqtt_cn", c->uplink.cn);
	STR("mqtt_ca", c->uplink.ca);
	STR("mqtt_cert", c->uplink.cert);
	STR("mqtt_key", c->uplink.key);
	return -1;
}

int config_parse(struct gw_config *c, const char *text)
{
	char line[512];
	int lineno = 0;

	while (*text) {
		const char *nl = strchr(text, '\n');
		size_t len = nl ? (size_t)(nl - text) : strlen(text);
		char *s, *eq;

		lineno++;
		if (len >= sizeof(line))
			return lineno;
		memcpy(line, text, len);
		line[len] = '\0';
		text += len + (nl ? 1 : 0);
		s = trim(line);
		if (*s == '\0' || *s == '#')
			continue;
		eq = strchr(s, '=');
		if (!eq)
			return lineno;
		*eq = '\0';
		if (set(c, trim(s), trim(eq + 1)) < 0)
			return lineno;
	}
	return 0;
}

int config_load(struct gw_config *c, const char *path)
{
	static char buf[16384];
	FILE *f = fopen(path, "re");
	size_t n;

	if (!f)
		return -errno;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';
	return config_parse(c, buf);
}
