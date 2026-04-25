/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
/*
 * gw-status UAPI: the gateway status LED and button (KUI-ST-*).
 *
 * Fixed-width types and no pointers inside the structures, so the 32-bit
 * and 64-bit layouts are identical and compat_ptr_ioctl() is enough.
 */
#ifndef _UAPI_GW_STATUS_H
#define _UAPI_GW_STATUS_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define GW_STATUS_MAGIC 'g'

enum gw_status_pattern {
	GW_PAT_OFF = 0,
	GW_PAT_ON,
	GW_PAT_SLOW,       /* 1 Hz, 50 % duty */
	GW_PAT_FAST,       /* 4 Hz, 50 % duty */
	GW_PAT_HEARTBEAT,  /* 100 ms on, 100 off, 100 on, 700 off */
	GW_PAT_COUNT,
};

#define GW_EVENT_SHORT 1   /* press shorter than 1 s */
#define GW_EVENT_LONG  2   /* press of 3 s or more */

struct gw_status_event {
	__u64 timestamp_ns;   /* CLOCK_MONOTONIC at release */
	__u32 type;           /* GW_EVENT_SHORT or GW_EVENT_LONG */
	__u32 seq;
};

struct gw_status_state {
	__u32 pattern;
	__u32 button_down;
	__u32 press_count;
	__u32 dropped;
};

#define GW_STATUS_SET_PATTERN  _IOW(GW_STATUS_MAGIC, 1, __u32)
#define GW_STATUS_GET_STATE    _IOR(GW_STATUS_MAGIC, 2, struct gw_status_state)
#define GW_STATUS_CLEAR_STATS  _IO(GW_STATUS_MAGIC, 3)

#endif /* _UAPI_GW_STATUS_H */
