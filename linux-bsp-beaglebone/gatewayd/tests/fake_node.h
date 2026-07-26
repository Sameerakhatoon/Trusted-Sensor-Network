/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A scripted UDS server behind a fake ISO-TP port, for the updater tests.
 * It answers like repo 3's application (or repo 2's bootloader when
 * bootloader_mode is set), records every request, and can inject NRCs,
 * 0x78 sequences, dropped responses and delays. Time is the test's fake
 * clock, so P2 and P2* are exercised at their real values without waiting.
 */
#ifndef FAKE_NODE_H
#define FAKE_NODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "isotp_port.h"

#define FN_MAX_LOG 4096
#define FN_MAX_Q 64

struct fn_pdu {
	uint8_t d[ISOTP_MAX_PDU];
	size_t n;
	uint64_t at_ns;
};

struct fake_node {
	/* node state, reported in 0xFD00 */
	uint8_t mode;                 /* FD10: 0 application */
	bool switch_to_bootloader;    /* 10 02 hands over to the bootloader */
	uint8_t running_slot;
	uint32_t version[3];
	uint32_t app_floor;
	uint16_t serial_floor;
	uint8_t flags;
	uint8_t slot_state[3];        /* FD00 bytes 3 to 5 (0xA5 confirmed) */
	uint8_t active_slot;          /* FD00 byte 1: the store's active slot */
	bool confirm_req;             /* NODE_STATUS confirmed in the trial boot */
	/* behaviour knobs */
	uint16_t max_block_len;       /* in the 0x74 reply (incl. SID and bsc) */
	int erase_78_count;           /* 7F 31 78 before the erase reply */
	uint64_t erase_78_gap_ns;     /* time between them */
	int drop_block;               /* drop the reply to this 0x36 block (once) */
	uint8_t nrc_on_sid;           /* answer this SID with ... */
	uint8_t nrc_value;            /* ... this NRC */
	int nrc_times;                /* ... this many times (-1 forever) */
	bool silent;                  /* never answer */
	bool reply_crc_on_exit;       /* repo 2's 77 <crc32> */
	uint8_t check_status;         /* 0xFF01 status */
	int polls_until_confirm;      /* FD00 polls after reset before confirming */
	bool roll_back;               /* trial fails: node returns to the old slot */
	bool stay_on_old;             /* the trial reset never leaves the old slot */
	bool silent_after_reset;      /* nothing answers after the trial reset */
	bool recovery_after_reset;    /* the trial reset ends in recovery: mode 1, slot none */
	bool no_fd10;                 /* NRC 0x31 for 0xFD10, as repo 3's application */
	bool self_commit;             /* commits at confirm, no second reset needed */
	bool fd00_confirm_bit;        /* repo 2 v0.2.1: FD00 byte 27 bit 6 shows the request */
	int session_lost_at_block;    /* after this many 0x36, act reset: 7F xx 7F until 10 02 */
	int lost_running_slot;        /* >= 0: the reset that loses the session comes */
	uint8_t lost_mode;            /* back running this slot, in this mode */
	bool session_lost;
	size_t fd00_len;              /* 0xFD00 reply length (35 when 0) */
	uint8_t erase_status;         /* 0xFF00 status byte */
	uint8_t dl_format;            /* 0x74 lengthFormatIdentifier (0x20) */
	uint32_t crc_xor;             /* corrupts the 77 <crc32> reply */
	int wrong_bsc_times;          /* 76 echoes bsc + 1 this many times (-1 forever) */
	uint8_t commit_nrc;           /* refuse the commit reset with this NRC ... */
	int commit_nrc_times;         /* ... this many times (-1 forever) */
	bool commit_drop;             /* commit, but lose the 51 01 (once) */
	unsigned int erases;
	/* observations */
	struct fn_pdu log[FN_MAX_LOG];
	unsigned int n_log;
	uint8_t flash[0x60000];
	uint32_t written;
	uint8_t bsc_seen[1024];
	unsigned int n_bsc;
	unsigned int tester_present;
	bool reset_seen;
	unsigned int commit_resets;
	uint8_t target;
	/* responses waiting for their time */
	struct fn_pdu q[FN_MAX_Q];
	unsigned int n_q;
	uint64_t (*now)(void);
};

extern const struct isotp_port_ops fake_isotp_ops;
void fake_node_init(struct fake_node *fn, uint64_t (*now)(void));
/* number of requests whose first byte is sid */
unsigned int fake_node_count(const struct fake_node *fn, uint8_t sid);

#endif
