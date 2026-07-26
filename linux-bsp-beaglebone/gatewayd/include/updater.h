/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Per-node firmware update state machine (spec 6.10, GW-UDS-01 to -12),
 * following the tester sequences of repo 2 (bootloader, 6.13.5) and repo 3
 * (application, docs/can/uds-application.md):
 *
 *   VERIFY_LOCAL -> READ_MODE -> READ_STATE -> VERIFY_NODE -> SESSION
 *   -> READ_MODE2 -> ERASE -> DOWNLOAD_REQ -> TRANSFER... -> TRANSFER_EXIT
 *   -> CHECK -> RESET -> CONFIRM [-> COMMIT -> CONFIRM] -> DONE
 *   COMMIT: one more 11 01 once NODE_STATUS shows the trial image's confirm
 *   request, so the bootloader commits the slot (repo 2 steps 13 to 15)
 *   ERASE .. CHECK on NRC 0x7F (the node reset): back to READ_MODE, so the
 *   node's state, the target slot and the build are read and chosen again,
 *   at most UPD_MAX_RESTARTS times (no resume in repo 2's protocol version 1)
 *   any step, on timeout after retries or an aborting NRC: ABORT_RESET -> FAILED
 *   VERIFY_LOCAL / VERIFY_NODE failing: REJECTED (no session change at all;
 *   VERIFY_LOCAL failing: no CAN traffic at all)
 *
 * The two server implementations differ in the erase request: the
 * application takes "31 01 FF00" and erases its own inactive slot, the
 * bootloader takes "31 01 FF00 44 <addr> <size>". Which server answers is
 * read from DID 0xFD10 after the session change, since the application may
 * hand over to the bootloader on "10 02".
 */
#ifndef GW_UPDATER_H
#define GW_UPDATER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "imgverify.h"
#include "isotp_port.h"
#include "loop.h"
#include "uds_client.h"

enum upd_state {
	UPD_IDLE = 0,
	UPD_VERIFY_LOCAL,
	UPD_READ_MODE,
	UPD_READ_STATE,
	UPD_VERIFY_NODE,
	UPD_SESSION,
	UPD_READ_MODE2,
	UPD_ERASE,
	UPD_DOWNLOAD_REQ,
	UPD_TRANSFER,
	UPD_TRANSFER_EXIT,
	UPD_CHECK,
	UPD_RESET,
	UPD_CONFIRM,
	UPD_DONE,
	UPD_ABORT_RESET,
	UPD_FAILED,
	UPD_REJECTED,
	UPD_COMMIT, /* 11 01 after the trial image asked to be confirmed */
};

enum upd_result {
	UPD_RES_NONE = 0,
	UPD_RES_SUCCESS,
	UPD_RES_ROLLED_BACK,
	UPD_RES_FAILED,
	UPD_RES_REJECTED,
};

#define UPD_MAX_RETRIES 3     /* GW-UDS-06, spec 6.10 failure modes */
#define UPD_MAX_RESTARTS 2    /* session lost mid-download: 10 02, erase again */
#define UPD_BUSY_RETRY_MS 100 /* NRC 0x21 */
#define UPD_BUSY_RETRIES 20
#define UPD_CONFIRM_POLL_MS 2000
#define UPD_MAX_BLOCK 4093u /* 4095-byte PDU minus SID and bsc */

struct updater;
typedef void (*upd_done_cb)(void *ctx, struct updater *u);

struct updater {
	uint8_t node;
	enum upd_state state;
	enum upd_result result;
	uint8_t last_nrc;
	uint8_t check_status; /* 0xFF01 status byte */
	char why[96];	      /* human-readable reason for the result */

	struct loop *loop;
	struct isotp_port *port;
	struct uds_client uds;
	const struct keyset *keys;

	const uint8_t *cand[2]; /* the slot A and slot B builds */
	size_t cand_len[2];
	const uint8_t *img; /* the chosen one */
	struct img_summary sum;
	struct node_boot_state before;
	uint8_t target_slot;
	bool bootloader_server;

	uint32_t block_len;
	uint32_t offset;
	uint32_t blocks_sent;
	uint32_t blocks_total;
	uint8_t bsc;
	int retries;
	int busy_retries;
	int timer;
	uint64_t confirm_deadline_ns;
	uint32_t confirm_timeout_s;
	bool seen_new_slot;
	/* What the CONFIRM polls saw after the reset, to tell a rollback (the
	 * old slot running in application mode) from a node that never
	 * answered or sits in the bootloader */
	bool seen_old_slot;
	bool after_valid;	      /* a well-formed 0xFD00 answer was seen */
	struct node_boot_state after; /* the latest one */
	uint32_t confirm_replies;     /* any answer, positive or negative */
	bool commit_sent;
	int commit_refusals; /* negative answers to the commit reset */
	int restarts;
	/* Whether the node's NODE_STATUS says the running trial image asked to
	 * be confirmed (trial_boot and confirmed, CAN contract). Repo 2's
	 * bs_confirm_current() only records the request: the bootloader makes
	 * the slot CONFIRMED and active at the next boot, so the tester resets
	 * the node once more to commit it (repo 3's T-RENODE-03 does the same;
	 * found by M13e). Set by the owner after updater_start(); NULL means
	 * the node commits by itself. */
	bool (*confirm_requested)(void *ctx, uint8_t node, uint32_t since);
	/* A mark taken when the trial reset is sent; confirm_requested() counts
	 * only NODE_STATUS frames newer than it, so bits from before the reset
	 * cannot be taken for the trial image's request. */
	uint32_t (*status_mark)(void *ctx, uint8_t node);
	uint32_t mark_at_reset;
	void *confirm_ctx;
	uint64_t started_ns;
	uint64_t finished_ns;

	upd_done_cb done;
	void *ctx;
};

/* Start an update. imgs holds one or two builds (the slot A and slot B
 * builds of one release); the gateway sends the one for the node's
 * inactive slot. The image buffers must stay valid until done is called. */
int updater_start(struct updater *u, uint8_t node, struct loop *loop, struct isotp_port *port,
		  const struct keyset *keys, const uint8_t *const imgs[], const size_t lens[],
		  unsigned int n_imgs, uint32_t confirm_timeout_s, upd_done_cb done, void *ctx);

/* Forward fd events of the node's ISO-TP socket. */
void updater_on_event(struct updater *u, uint32_t events);

/* Abort a running update (gwctl or shutdown): reset the node, report FAILED. */
void updater_abort(struct updater *u, const char *why);

bool updater_active(const struct updater *u);
const char *upd_state_name(enum upd_state s);
const char *upd_result_name(enum upd_result r);

/* NRC decision table (GW-UDS-07). */
enum nrc_action { NRC_ABORT = 0, NRC_RETRY_BUSY, NRC_WAIT };
enum nrc_action upd_nrc_action(uint8_t nrc);

#endif /* GW_UPDATER_H */
