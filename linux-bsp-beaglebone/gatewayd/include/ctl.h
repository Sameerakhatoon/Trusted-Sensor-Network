/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Control socket (GW-SYS-04): AF_UNIX SOCK_SEQPACKET at /run/gatewayd/ctl.
 * One JSON object per message in, one JSON object per message out. Only
 * root, the daemon's own user and members of group gwadmin are served;
 * membership is checked from SO_PEERCRED, never from anything the client
 * says about itself.
 */
#ifndef GW_CTL_H
#define GW_CTL_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#include "loop.h"

#define CTL_MAX_CLIENTS 8
#define CTL_MSG_MAX 4096
#define CTL_REPLY_MAX 16384

/* Handle one command; write the reply JSON into out. */
typedef void (*ctl_handler)(void *ctx, const char *cmd_json, char *out, size_t cap);
/* Is the peer allowed? Replaced by tests (T-HOST-07). */
typedef bool (*ctl_peer_check)(uid_t uid, gid_t gid, gid_t admin_gid, uid_t self_uid);

struct ctl {
	int lfd;
	int clients[CTL_MAX_CLIENTS];
	struct loop *loop;
	ctl_handler handler;
	ctl_peer_check check;
	void *ctx;
	gid_t admin_gid;
	uid_t self_uid;
	unsigned long refused;
	unsigned long served;
};

/* The default check: uid 0, self, primary gid == admin_gid, or admin_gid
 * among the peer user's supplementary groups. */
bool ctl_default_peer_check(uid_t uid, gid_t gid, gid_t admin_gid, uid_t self_uid);

int ctl_open(struct ctl *c, struct loop *loop, const char *path, const char *admin_group,
	     ctl_handler h, void *ctx);
void ctl_close(struct ctl *c, const char *path);

/* Process one received message from a peer with the given credentials;
 * exposed for tests. Writes the reply into out. Returns false if refused. */
bool ctl_process(struct ctl *c, uid_t uid, gid_t gid, const char *msg, char *out, size_t cap);

#endif /* GW_CTL_H */
