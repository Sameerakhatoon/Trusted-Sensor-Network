/* SPDX-License-Identifier: Apache-2.0 */
/*
 * gwctl: the operator's client for gatewayd's control socket, and the
 * on-device half of MQTT certificate enrolment.
 *
 *   gwctl status
 *   gwctl telemetry --node N
 *   gwctl update --node N [--wait] IMAGE_A [IMAGE_B]
 *   gwctl progress --node N
 *   gwctl abort --node N
 *   gwctl pki csr [--key FILE] --cn gw-xxxxxxxx      > gw.csr
 *   gwctl pki install CERT CHAIN [--out FILE]
 *   gwctl pki days [--cert FILE]
 *
 * The private key for MQTT is generated here, on the gateway, and never
 * leaves it (UP-MQ-03): only the CSR goes to the developer machine.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "json.h"
#include "uplink.h"

#define CTL_REPLY_BUF 16384

static const char *sock_path = "/run/gatewayd/ctl";

static int transact(const char *req, char *resp, size_t cap)
{
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	ssize_t n;

	if (fd < 0)
		return -errno;
	strncpy(a.sun_path, sock_path, sizeof(a.sun_path) - 1);
	if (connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0 ||
	    send(fd, req, strlen(req), 0) < 0) {
		int e = -errno;

		close(fd);
		return e;
	}
	n = recv(fd, resp, cap - 1, 0);
	close(fd);
	if (n < 0)
		return -errno;
	resp[n] = '\0';
	return 0;
}

static int run(const char *req)
{
	static char resp[CTL_REPLY_BUF];
	int rc = transact(req, resp, sizeof(resp));

	if (rc < 0) {
		fprintf(stderr, "gwctl: %s: %s\n", sock_path, strerror(-rc));
		return 1;
	}
	puts(resp);
	return strstr(resp, "\"ok\":true") ? 0 : 1;
}

static int pki_csr(const char *keyfile, const char *cn)
{
	EVP_PKEY *pkey = NULL;
	X509_REQ *req = NULL;
	X509_NAME *name;
	FILE *f;
	int rc = 1;

	if (!cn) {
		fprintf(stderr, "gwctl pki csr: --cn gw-xxxxxxxx is required\n");
		return 2;
	}
	f = fopen(keyfile, "re");
	if (f) {
		pkey = PEM_read_PrivateKey(f, NULL, NULL, NULL);
		fclose(f);
	} else {
		/* a new key only if none exists: renewal reuses nothing else */
		mode_t old = umask(077);

		pkey = EVP_EC_gen("P-256");
		f = fopen(keyfile, "we");
		umask(old);
		if (!pkey || !f || !PEM_write_PrivateKey(f, pkey, NULL, NULL, 0, NULL, NULL)) {
			fprintf(stderr, "gwctl: cannot write %s\n", keyfile);
			if (f)
				fclose(f);
			goto out;
		}
		fclose(f);
		(void)chmod(keyfile, 0600);
	}
	if (!pkey)
		goto out;
	req = X509_REQ_new();
	name = X509_REQ_get_subject_name(req);
	if (!X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)cn, -1, -1,
					0) ||
	    !X509_REQ_set_pubkey(req, pkey) || !X509_REQ_sign(req, pkey, EVP_sha256()))
		goto out;
	rc = PEM_write_X509_REQ(stdout, req) ? 0 : 1;
out:
	X509_REQ_free(req);
	EVP_PKEY_free(pkey);
	return rc;
}

static int copy_append(FILE *out, const char *path)
{
	char buf[4096];
	size_t n;
	FILE *in = fopen(path, "re");

	if (!in)
		return -1;
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
		fwrite(buf, 1, n, out);
	fclose(in);
	return 0;
}

static int pki_install(const char *cert, const char *chain, const char *out)
{
	char tmp[PATH_MAX];
	FILE *f;

	snprintf(tmp, sizeof(tmp), "%s.new", out);
	f = fopen(tmp, "we");
	/* leaf first, then the intermediate(s) (spec 6.13 gotcha) */
	if (!f || copy_append(f, cert) < 0 || (chain && copy_append(f, chain) < 0)) {
		fprintf(stderr, "gwctl: cannot assemble %s\n", out);
		if (f)
			fclose(f);
		return 1;
	}
	fclose(f);
	if (rename(tmp, out) < 0) { /* atomic: the old cert stays valid until now */
		perror("rename");
		return 1;
	}
	printf("installed %s, %ld days left\n", out, uplink_cert_days_left(out));
	return 0;
}

static void usage(void)
{
	fprintf(stderr, "usage: gwctl [-s socket] status | telemetry --node N |\n"
			"       update --node N [--wait] IMAGE_A [IMAGE_B] | progress --node N |\n"
			"       abort --node N | quiet [TIMEOUT_S] | wake | crash --node N |\n"
			"       pki csr --cn CN [--key F] | pki install CERT CHAIN\n"
			"       [--out F] | pki days [--cert F]\n");
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{"node", required_argument, NULL, 'n'},
		{"wait", no_argument, NULL, 'w'},
		{"key", required_argument, NULL, 'k'},
		{"cn", required_argument, NULL, 'c'},
		{"out", required_argument, NULL, 'o'},
		{"cert", required_argument, NULL, 'C'},
		{NULL, 0, NULL, 0},
	};
	int opt;

	while ((opt = getopt_long(argc, argv, "+s:", opts, NULL)) != -1) {
		if (opt == 's')
			sock_path = optarg;
		else
			break;
	}
	if (optind >= argc) {
		usage();
		return 2;
	}
	{
		const char *cmd = argv[optind];
		char sub[16] = "";
		const char *key = "/data/gatewayd/mqtt.key", *cn = NULL;
		const char *out = "/data/gatewayd/mqtt.crt", *cert = "/data/gatewayd/mqtt.crt";
		long node = -1;
		bool wait = false;
		char req[2048];

		if (strcmp(cmd, "pki") == 0 && optind + 1 < argc)
			snprintf(sub, sizeof(sub), "%s", argv[++optind]);
		optind++;
		while ((opt = getopt_long(argc, argv, "", opts, NULL)) != -1) {
			switch (opt) {
			case 'n': node = strtol(optarg, NULL, 10); break;
			case 'w': wait = true; break;
			case 'k': key = optarg; break;
			case 'c': cn = optarg; break;
			case 'o': out = optarg; break;
			case 'C': cert = optarg; break;
			default: usage(); return 2;
			}
		}
		if (strcmp(cmd, "status") == 0)
			return run("{\"cmd\":\"status\"}");
		if (strcmp(cmd, "quiet") == 0) {
			/* the whole bus: every online node, and the gateway's own
			 * heartbeat (quiet.h); 0 = until woken */
			char *end = NULL;
			long t = optind < argc ? strtol(argv[optind], &end, 10) : 0;

			if ((end && *end) || t < 0 || t > 65535) {
				usage();
				return 2;
			}
			snprintf(req, sizeof(req), "{\"cmd\":\"quiet\",\"timeout\":%ld}", t);
			return run(req);
		}
		if (strcmp(cmd, "wake") == 0)
			return run("{\"cmd\":\"wake\"}");
		if (strcmp(cmd, "crash") == 0) {
			/* read the node's DID 0xFD23 (layout 1 or 2) through the gateway */
			static char resp[CTL_REPLY_BUF];
			char state[16] = "";

			if (node < 1) {
				usage();
				return 2;
			}
			snprintf(req, sizeof(req), "{\"cmd\":\"crash\",\"node\":%ld,\"start\":1}",
				 node);
			if (transact(req, resp, sizeof(resp)) < 0)
				return 1;
			snprintf(req, sizeof(req), "{\"cmd\":\"crash\",\"node\":%ld}", node);
			for (int i = 0; i < 60; i++) {
				(void)json_get_str(resp, "state", state, sizeof(state));
				if (strcmp(state, "reading") != 0)
					break;
				usleep(500000);
				if (transact(req, resp, sizeof(resp)) < 0)
					return 1;
			}
			puts(resp);
			return strcmp(state, "done") == 0 ? 0 : 1;
		}
		if (strcmp(cmd, "telemetry") == 0 || strcmp(cmd, "progress") == 0 ||
		    strcmp(cmd, "abort") == 0) {
			snprintf(req, sizeof(req), "{\"cmd\":\"%s\",\"node\":%ld}", cmd, node);
			return run(req);
		}
		if (strcmp(cmd, "update") == 0) {
			struct jbuf b;
			int rc;

			if (node < 1 || optind >= argc || argc - optind > 2) {
				usage();
				return 2;
			}
			jb_init(&b, req, sizeof(req));
			jb_printf(&b, "{\"cmd\":\"update\",\"node\":%ld,\"images\":[", node);
			for (int i = optind; i < argc; i++) {
				char abs[PATH_MAX];

				if (!realpath(argv[i], abs)) {
					perror(argv[i]);
					return 1;
				}
				if (i > optind)
					jb_raw(&b, ",");
				jb_str(&b, abs);
			}
			jb_raw(&b, "]}");
			rc = run(req);
			while (wait && rc == 0) {
				static char resp[CTL_REPLY_BUF];
				char state[32] = "";

				sleep(1);
				snprintf(req, sizeof(req), "{\"cmd\":\"progress\",\"node\":%ld}",
					 node);
				if (transact(req, resp, sizeof(resp)) < 0)
					return 1;
				(void)json_get_str(resp, "state", state, sizeof(state));
				fprintf(stderr, "\r%s", resp);
				if (strcmp(state, "DONE") == 0 || strcmp(state, "FAILED") == 0 ||
				    strcmp(state, "REJECTED") == 0 || strcmp(state, "IDLE") == 0) {
					char res[32] = "";

					fputc('\n', stderr);
					(void)json_get_str(resp, "result", res, sizeof(res));
					return strcmp(res, "success") == 0 ? 0 : 1;
				}
			}
			return rc;
		}
		if (strcmp(cmd, "pki") == 0) {
			if (strcmp(sub, "csr") == 0)
				return pki_csr(key, cn);
			if (strcmp(sub, "install") == 0 && optind < argc)
				return pki_install(argv[optind],
						   optind + 1 < argc ? argv[optind + 1] : NULL,
						   out);
			if (strcmp(sub, "days") == 0) {
				long d = uplink_cert_days_left(cert);

				printf("%ld\n", d);
				return d < 0 ? 1 : 0;
			}
		}
	}
	usage();
	return 2;
}
