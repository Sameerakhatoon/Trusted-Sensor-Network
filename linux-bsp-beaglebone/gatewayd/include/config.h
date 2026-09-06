/* SPDX-License-Identifier: Apache-2.0 */
/* gatewayd.conf: one "key = value" per line, '#' comments. */
#ifndef GW_CONFIG_H
#define GW_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#include "uplink.h"

struct gw_config {
	char can_if[16];
	char db_path[256];
	char ctl_path[256];
	char admin_group[32];
	char node_keys[256];
	char iio_name[32];
	char iio_trigger[64];
	char sysfs_root[128];
	char dev_root[128];
	uint32_t ring_samples;
	uint64_t max_rows;
	uint32_t store_unwritable_s;
	uint16_t node_board_rev;
	uint16_t node_flash_kb;
	bool production_keys;
	uint32_t confirm_timeout_s;
	uint32_t uds_p2_min_ms;
	bool send_heartbeat;
	struct uplink_cfg uplink;
};

void config_defaults(struct gw_config *c);
/* Returns 0, or the 1-based number of the first bad line. */
int config_parse(struct gw_config *c, const char *text);
int config_load(struct gw_config *c, const char *path);

#endif /* GW_CONFIG_H */
