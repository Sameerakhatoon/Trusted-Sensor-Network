/* SPDX-License-Identifier: Apache-2.0 */
/*
 * One ISO-TP channel to one node, behind an ops table (C7). The real port is
 * a kernel CAN_ISOTP socket (GW-UDS-01); the host tests script a fake that
 * records every request and plays back responses.
 */
#ifndef GW_ISOTP_PORT_H
#define GW_ISOTP_PORT_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define ISOTP_MAX_PDU 4095u

struct isotp_port;

struct isotp_port_ops {
	int (*open)(struct isotp_port *p, const char *ifname, uint32_t tx_id, uint32_t rx_id,
		    uint8_t pad);
	/* Whole PDU or -errno; -EAGAIN while a multi-frame send is in progress. */
	ssize_t (*send)(struct isotp_port *p, const uint8_t *buf, size_t len);
	/* Whole PDU, 0 if nothing is pending, or -errno. */
	ssize_t (*recv)(struct isotp_port *p, uint8_t *buf, size_t cap);
	int (*fd)(const struct isotp_port *p);
	void (*close)(struct isotp_port *p);
};

struct isotp_port {
	const struct isotp_port_ops *ops;
	void *impl;
	int sock;
	uint32_t tx_id;
	uint32_t rx_id;
};

extern const struct isotp_port_ops isotp_port_socket_ops;

/* node_idx = node number - 1 (shared contract). */
uint32_t isotp_req_id(uint8_t node);
uint32_t isotp_resp_id(uint8_t node);

#endif /* GW_ISOTP_PORT_H */
