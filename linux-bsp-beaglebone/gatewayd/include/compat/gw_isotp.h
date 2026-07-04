/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The kernel's CAN_ISOTP UAPI (include/uapi/linux/can/isotp.h, mainline
 * since 5.10). The Bootlin "stable" toolchain ships 5.4 headers, which do
 * not have it, while the target kernel (7.x) supports the protocol. When
 * the header is missing, the constants and structures below are used; they
 * are the ABI, which the kernel keeps stable.
 */
#ifndef GW_COMPAT_ISOTP_H
#define GW_COMPAT_ISOTP_H

#if defined(__has_include)
/* cppcheck-suppress preprocessorErrorDirective ; cppcheck 2.13 cannot
 * evaluate __has_include and reports a bogus division-by-zero here */
#if __has_include(<linux/can/isotp.h>)
#include <linux/can/isotp.h>
#define GW_HAVE_ISOTP_H 1
#endif
#endif

#ifndef GW_HAVE_ISOTP_H
#include <linux/types.h>

#ifndef CAN_ISOTP
#define CAN_ISOTP 6
#endif
#define SOL_CAN_ISOTP (SOL_CAN_BASE + CAN_ISOTP)
#define CAN_ISOTP_OPTS 1
#define CAN_ISOTP_RECV_FC 2
#define CAN_ISOTP_TX_STMIN 3
#define CAN_ISOTP_RX_STMIN 4
#define CAN_ISOTP_LL_OPTS 5

struct can_isotp_options {
	__u32 flags;
	__u32 frame_txtime;
	__u8 ext_address;
	__u8 txpad_content;
	__u8 rxpad_content;
	__u8 rx_ext_address;
};

struct can_isotp_fc_options {
	__u8 bs;
	__u8 stmin;
	__u8 wftmax;
};

#define CAN_ISOTP_LISTEN_MODE   0x0001
#define CAN_ISOTP_EXTEND_ADDR   0x0002
#define CAN_ISOTP_TX_PADDING    0x0004
#define CAN_ISOTP_RX_PADDING    0x0008
#define CAN_ISOTP_CHK_PAD_LEN   0x0010
#define CAN_ISOTP_CHK_PAD_DATA  0x0020
#define CAN_ISOTP_HALF_DUPLEX   0x0040
#define CAN_ISOTP_FORCE_TXSTMIN 0x0080
#define CAN_ISOTP_FORCE_RXSTMIN 0x0100
#define CAN_ISOTP_RX_EXT_ADDR   0x0200
#define CAN_ISOTP_WAIT_TX_DONE  0x0400
#endif

#endif /* GW_COMPAT_ISOTP_H */
