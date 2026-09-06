/* SPDX-License-Identifier: Apache-2.0 */
#define _GNU_SOURCE
#include "ctl.h"

#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

bool ctl_default_peer_check(uid_t uid, gid_t gid, gid_t admin_gid, uid_t self_uid)
{
	struct passwd *pw;
	gid_t groups[64];
	int n = 64;

	if (uid == 0 || uid == self_uid || gid == admin_gid)
		return true;
	if (admin_gid == (gid_t)-1)
		return false;
	pw = getpwuid(uid);
	if (!pw || getgrouplist(pw->pw_name, pw->pw_gid, groups, &n) < 0)
		return false;
	for (int i = 0; i < n; i++)
		if (groups[i] == admin_gid)
			return true;
	return false;
}

bool ctl_process(struct ctl *c, uid_t uid, gid_t gid, const char *msg, char *out, size_t cap)
{
	if (!c->check(uid, gid, c->admin_gid, c->self_uid)) {
		c->refused++;
		snprintf(out, cap, "{\"ok\":false,\"error\":\"permission denied\"}");
		return false;
	}
	c->served++;
	c->handler(c->ctx, msg, out, cap);
	return true;
}

static void client_cb(void *ctx, uint32_t events);

static void drop_client(struct ctl *c, int fd)
{
	loop_del_fd(c->loop, fd);
	close(fd);
	for (int i = 0; i < CTL_MAX_CLIENTS; i++)
		if (c->clients[i] == fd)
			c->clients[i] = -1;
}

static struct ctl *g_ctl; /* one control socket per process */

static void client_cb(void *ctx, uint32_t events)
{
	struct ctl *c = g_ctl;
	int fd = (int)(intptr_t)ctx;
	static char msg[CTL_MSG_MAX + 1];
	static char out[CTL_REPLY_MAX];
	struct ucred cred;
	socklen_t cl = sizeof(cred);
	ssize_t n;

	if (events & (EPOLLHUP | EPOLLERR)) {
		drop_client(c, fd);
		return;
	}
	n = recv(fd, msg, CTL_MSG_MAX, MSG_DONTWAIT);
	if (n <= 0) {
		if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
			drop_client(c, fd);
		return;
	}
	msg[n] = '\0';
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &cl) < 0) {
		drop_client(c, fd);
		return;
	}
	(void)ctl_process(c, cred.uid, cred.gid, msg, out, sizeof(out));
	(void)send(fd, out, strlen(out), MSG_NOSIGNAL | MSG_DONTWAIT);
}

static void listen_cb(void *ctx, uint32_t events)
{
	struct ctl *c = ctx;
	int fd;

	(void)events;
	while ((fd = accept4(c->lfd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC)) >= 0) {
		int slot = -1;

		for (int i = 0; i < CTL_MAX_CLIENTS; i++)
			if (c->clients[i] < 0)
				slot = i;
		if (slot < 0 ||
		    loop_add_fd(c->loop, fd, EPOLLIN, client_cb, (void *)(intptr_t)fd) < 0) {
			close(fd);
			continue;
		}
		c->clients[slot] = fd;
	}
}

int ctl_open(struct ctl *c, struct loop *loop, const char *path, const char *admin_group,
	     ctl_handler h, void *ctx)
{
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	struct group *gr = getgrnam(admin_group);

	memset(c, 0, sizeof(*c));
	for (int i = 0; i < CTL_MAX_CLIENTS; i++)
		c->clients[i] = -1;
	c->loop = loop;
	c->handler = h;
	c->ctx = ctx;
	c->check = ctl_default_peer_check;
	c->self_uid = getuid();
	c->admin_gid = gr ? gr->gr_gid : (gid_t)-1;
	g_ctl = c;
	if (strlen(path) >= sizeof(a.sun_path))
		return -ENAMETOOLONG;
	strncpy(a.sun_path, path, sizeof(a.sun_path) - 1);
	c->lfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (c->lfd < 0)
		return -errno;
	(void)unlink(path);
	if (bind(c->lfd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(c->lfd, 4) < 0)
		goto fail;
	/* group gwadmin may connect; the peer check is the real gate */
	if (gr)
		if (chown(path, (uid_t)-1, gr->gr_gid) < 0) {
			/* not fatal: the SO_PEERCRED check is the real gate */
		}
	(void)chmod(path, 0660);
	return loop_add_fd(loop, c->lfd, EPOLLIN, listen_cb, c);
fail: {
	int e = -errno;

	close(c->lfd);
	c->lfd = -1;
	return e;
}
}

void ctl_close(struct ctl *c, const char *path)
{
	for (int i = 0; i < CTL_MAX_CLIENTS; i++)
		if (c->clients[i] >= 0)
			drop_client(c, c->clients[i]);
	if (c->lfd >= 0) {
		loop_del_fd(c->loop, c->lfd);
		close(c->lfd);
	}
	c->lfd = -1;
	if (path)
		(void)unlink(path);
}
