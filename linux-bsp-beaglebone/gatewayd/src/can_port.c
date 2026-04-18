/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SocketCAN raw port. Filters (CAN_RAW_FILTER) admit only the telemetry
 * identifiers of the generated table, so the ISO-TP traffic of an update
 * never wakes this socket; an error mask admits controller and bus-off
 * error frames. SO_TIMESTAMP gives each frame its kernel receive time.
 */
#include "can_port.h"

#include <errno.h>
#include <linux/can.h>
#include <linux/can/error.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "can_table.h"

static int sc_open(struct can_port *p, const char *ifname)
{
	struct sockaddr_can addr;
	struct ifreq ifr;
	struct can_filter flt[64];
	unsigned int n = 0;
	can_err_mask_t emask = CAN_ERR_CRTL | CAN_ERR_BUSOFF | CAN_ERR_RESTARTED |
			       CAN_ERR_BUSERROR | CAN_ERR_ACK | CAN_ERR_PROT;
	int one = 1;

	p->sock = socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);
	if (p->sock < 0)
		return -errno;
	for (size_t i = 0; i < can_n_msgs && n < 64; i++) {
		const struct can_msg_def *d = &can_msgs[i];

		if (!d->from_node)
			continue;
		if (d->per_node) {
			/* base + 1 .. base + 8: one filter on the 4 low bits is
			 * not exact, so list them individually */
			for (unsigned int k = can_node_min; k <= can_node_max && n < 64; k++) {
				flt[n].can_id = d->base_id + k;
				flt[n].can_mask = CAN_SFF_MASK | CAN_EFF_FLAG | CAN_RTR_FLAG;
				n++;
			}
		} else {
			flt[n].can_id = d->base_id;
			flt[n].can_mask = CAN_SFF_MASK | CAN_EFF_FLAG | CAN_RTR_FLAG;
			n++;
		}
	}
	if (setsockopt(p->sock, SOL_CAN_RAW, CAN_RAW_FILTER, flt,
		       (socklen_t)(n * sizeof(flt[0]))) < 0 ||
	    setsockopt(p->sock, SOL_CAN_RAW, CAN_RAW_ERR_FILTER, &emask, sizeof(emask)) < 0 ||
	    setsockopt(p->sock, SOL_SOCKET, SO_TIMESTAMP, &one, sizeof(one)) < 0)
		goto fail;

	memset(&ifr, 0, sizeof(ifr));
	strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
	if (ioctl(p->sock, SIOCGIFINDEX, &ifr) < 0)
		goto fail;
	memset(&addr, 0, sizeof(addr));
	addr.can_family = AF_CAN;
	addr.can_ifindex = ifr.ifr_ifindex;
	if (bind(p->sock, (struct sockaddr *)&addr, sizeof(addr)) < 0)
		goto fail;
	return 0;
fail:
	{
		int e = -errno;

		close(p->sock);
		p->sock = -1;
		return e;
	}
}

static int sc_recv(struct can_port *p, struct gw_frame *f, uint64_t *ts_ns)
{
	struct can_frame cf;
	struct iovec iov = { .iov_base = &cf, .iov_len = sizeof(cf) };
	char ctrl[CMSG_SPACE(sizeof(struct timeval))];
	struct msghdr msg = {
		.msg_iov = &iov, .msg_iovlen = 1,
		.msg_control = ctrl, .msg_controllen = sizeof(ctrl),
	};
	ssize_t n = recvmsg(p->sock, &msg, 0);

	if (n < 0)
		return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -errno;
	if ((size_t)n != sizeof(cf)) {
		p->rx_errors++;
		return -EBADMSG;
	}
	f->can_id = cf.can_id;
	f->dlc = cf.can_dlc > 8 ? 8 : cf.can_dlc; /* can_dlc: 5.4 headers have no len */
	memcpy(f->data, cf.data, 8);
	*ts_ns = 0;
	for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
		if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SO_TIMESTAMP) {
			struct timeval tv;

			memcpy(&tv, CMSG_DATA(c), sizeof(tv));
			*ts_ns = (uint64_t)tv.tv_sec * 1000000000u + (uint64_t)tv.tv_usec * 1000u;
		}
	}
	p->rx_frames++;
	return 1;
}

static int sc_send(struct can_port *p, const struct gw_frame *f)
{
	struct can_frame cf;

	memset(&cf, 0, sizeof(cf));
	cf.can_id = f->can_id;
	cf.can_dlc = f->dlc;
	memcpy(cf.data, f->data, 8);
	if (write(p->sock, &cf, sizeof(cf)) != (ssize_t)sizeof(cf)) {
		p->tx_errors++;
		return -errno;
	}
	p->tx_frames++;
	return 0;
}

static int sc_fd(const struct can_port *p)
{
	return p->sock;
}

static void sc_close(struct can_port *p)
{
	if (p->sock >= 0)
		close(p->sock);
	p->sock = -1;
}

const struct can_port_ops can_port_socketcan_ops = {
	.open = sc_open, .recv = sc_recv, .send = sc_send, .fd = sc_fd, .close = sc_close,
};

void can_health_update(struct can_health *h, const struct gw_frame *f)
{
	uint32_t cls = f->can_id & CAN_ERR_MASK;

	h->err_frames++;
	if (cls & CAN_ERR_CRTL) {
		uint8_t d1 = f->data[1];

		if (d1 & (CAN_ERR_CRTL_RX_OVERFLOW | CAN_ERR_CRTL_TX_OVERFLOW))
			h->rx_overflows++;
		if (d1 & (CAN_ERR_CRTL_RX_PASSIVE | CAN_ERR_CRTL_TX_PASSIVE))
			h->state = CAN_CTRL_PASSIVE;
		else if (d1 & (CAN_ERR_CRTL_RX_WARNING | CAN_ERR_CRTL_TX_WARNING))
			h->state = CAN_CTRL_WARNING;
		else if (d1 & CAN_ERR_CRTL_ACTIVE)
			h->state = CAN_CTRL_ERROR_ACTIVE;
	}
	if (cls & CAN_ERR_BUSOFF) {
		h->state = CAN_CTRL_BUS_OFF;
		h->bus_off_events++;
	}
	if (cls & CAN_ERR_RESTARTED) {
		h->state = CAN_CTRL_ERROR_ACTIVE;
		h->restarts++;
	}
#ifdef CAN_ERR_CNT
	if (cls & CAN_ERR_CNT) {
#else
	{
#endif
		/* error counters ride in bytes 6 and 7 (linux/can/error.h) */
		h->tx_err_counter = f->data[6];
		h->rx_err_counter = f->data[7];
	}
}

const char *can_ctrl_state_name(enum can_ctrl_state s)
{
	switch (s) {
	case CAN_CTRL_ERROR_ACTIVE: return "ERROR-ACTIVE";
	case CAN_CTRL_WARNING: return "ERROR-WARNING";
	case CAN_CTRL_PASSIVE: return "ERROR-PASSIVE";
	case CAN_CTRL_BUS_OFF: return "BUS-OFF";
	default: return "UNKNOWN";
	}
}
