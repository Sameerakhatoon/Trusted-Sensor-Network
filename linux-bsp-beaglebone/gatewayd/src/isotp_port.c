/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Kernel ISO-TP socket (Documentation/networking/iso15765-2.rst):
 * normal addressing, TX and RX padding with 0xCC, padding length checked.
 * The node's flow control (BS 8, STmin 1 ms) is enforced by the kernel on
 * transmit. Our own flow control towards the node asks for everything at
 * once (BS 0, STmin 0), which a node sending at most a 4095-byte response
 * handles easily.
 */
#include "isotp_port.h"

#include <errno.h>
#include <linux/can.h>
#include <net/if.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "can_table.h"
#include "compat/gw_isotp.h"

uint32_t isotp_req_id(uint8_t node)
{
	return can_uds.phys_req_base + (uint32_t)(node - 1u);
}

uint32_t isotp_resp_id(uint8_t node)
{
	return can_uds.phys_resp_base + (uint32_t)(node - 1u);
}

static int so_open(struct isotp_port *p, const char *ifname, uint32_t tx_id, uint32_t rx_id,
		   uint8_t pad)
{
	struct can_isotp_options opts;
	struct can_isotp_fc_options fc;
	struct sockaddr_can addr;
	struct ifreq ifr;

	p->sock = socket(PF_CAN, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_ISOTP);
	if (p->sock < 0)
		return -errno;
	memset(&opts, 0, sizeof(opts));
	opts.flags = CAN_ISOTP_TX_PADDING | CAN_ISOTP_RX_PADDING | CAN_ISOTP_CHK_PAD_LEN;
	opts.txpad_content = pad;
	opts.rxpad_content = pad;
	memset(&fc, 0, sizeof(fc));
	if (setsockopt(p->sock, SOL_CAN_ISOTP, CAN_ISOTP_OPTS, &opts, sizeof(opts)) < 0 ||
	    setsockopt(p->sock, SOL_CAN_ISOTP, CAN_ISOTP_RECV_FC, &fc, sizeof(fc)) < 0)
		goto fail;
	memset(&ifr, 0, sizeof(ifr));
	strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
	if (ioctl(p->sock, SIOCGIFINDEX, &ifr) < 0)
		goto fail;
	memset(&addr, 0, sizeof(addr));
	addr.can_family = AF_CAN;
	addr.can_ifindex = ifr.ifr_ifindex;
	addr.can_addr.tp.tx_id = tx_id;
	addr.can_addr.tp.rx_id = rx_id;
	if (bind(p->sock, (struct sockaddr *)&addr, sizeof(addr)) < 0)
		goto fail;
	p->tx_id = tx_id;
	p->rx_id = rx_id;
	return 0;
fail:
	{
		int e = -errno;

		close(p->sock);
		p->sock = -1;
		return e;
	}
}

static ssize_t so_send(struct isotp_port *p, const uint8_t *buf, size_t len)
{
	ssize_t n = write(p->sock, buf, len);

	if (n < 0)
		return -errno;
	return n == (ssize_t)len ? n : -EIO;
}

static ssize_t so_recv(struct isotp_port *p, uint8_t *buf, size_t cap)
{
	ssize_t n = read(p->sock, buf, cap);

	if (n < 0)
		return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -errno;
	return n;
}

static int so_fd(const struct isotp_port *p)
{
	return p->sock;
}

static void so_close(struct isotp_port *p)
{
	if (p->sock >= 0)
		close(p->sock);
	p->sock = -1;
}

const struct isotp_port_ops isotp_port_socket_ops = {
	.open = so_open, .send = so_send, .recv = so_recv, .fd = so_fd, .close = so_close,
};
