/* SPDX-License-Identifier: Apache-2.0 */
/*
 * CAN_RAW port behind a small ops table (C7 HAL boundary). The real port
 * uses a non-blocking SocketCAN raw socket with kernel filters; host tests
 * use a fake that replays candump -L logs, so decoding and node state run
 * without a kernel.
 */
#ifndef GW_CAN_PORT_H
#define GW_CAN_PORT_H

#include <stdint.h>

#include "decode.h"

/* can_id carries the SocketCAN flag bits: error frames keep CAN_ERR_FLAG. */
#define GW_CAN_ERR_FLAG 0x20000000u
#define GW_CAN_EFF_FLAG 0x80000000u
#define GW_CAN_RTR_FLAG 0x40000000u

struct can_port;

struct can_port_ops {
	int (*open)(struct can_port *p, const char *ifname);
	/* 1: one frame stored; 0: nothing pending; < 0: -errno */
	int (*recv)(struct can_port *p, struct gw_frame *f, uint64_t *ts_ns);
	int (*send)(struct can_port *p, const struct gw_frame *f);
	int (*fd)(const struct can_port *p);
	void (*close)(struct can_port *p);
};

struct can_port {
	const struct can_port_ops *ops;
	void *impl;
	int sock;
	uint64_t rx_frames;
	uint64_t rx_errors;
	uint64_t tx_frames;
	uint64_t tx_errors;
};

extern const struct can_port_ops can_port_socketcan_ops;

/* Controller state derived from error frames (CAN-LNK-06). */
enum can_ctrl_state {
	CAN_CTRL_ERROR_ACTIVE = 0,
	CAN_CTRL_WARNING,
	CAN_CTRL_PASSIVE,
	CAN_CTRL_BUS_OFF,
	CAN_CTRL_UNKNOWN,
};

struct can_health {
	enum can_ctrl_state state;
	uint32_t err_frames;
	uint32_t rx_overflows;
	uint32_t bus_off_events;
	uint32_t restarts;
	uint8_t tx_err_counter;
	uint8_t rx_err_counter;
};

/* Update h from one error frame (can_id has GW_CAN_ERR_FLAG set). */
void can_health_update(struct can_health *h, const struct gw_frame *f);
const char *can_ctrl_state_name(enum can_ctrl_state s);

#endif /* GW_CAN_PORT_H */
