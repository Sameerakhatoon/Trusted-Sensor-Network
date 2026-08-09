#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""A minimal Eclipse hawkBit DDI server for the M15 OTA demo.

This stands in for a hawkBit management server so rauc-hawkbit-updater on the
QEMU gateway has something to poll. It serves one rollout: a single signed
RAUC bundle offered to one controller (the gateway's target name). It
implements only the Direct Device Integration (DDI) API that the updater
uses, over HTTPS with mutual TLS:

  GET  /{tenant}/controller/v1/{cid}
        the base poll: polling sleep, and a deploymentBase link while the
        bundle is still pending for this controller;
  GET  /{tenant}/controller/v1/{cid}/deploymentBase/{actionId}
        the deployment: one chunk, one artifact, its size and sha1/sha256/md5,
        and the artifact download link;
  GET  /{tenant}/controller/v1/{cid}/softwaremodules/{sm}/artifacts/{name}
        the bundle bytes;
  POST /{tenant}/controller/v1/{cid}/deploymentBase/{actionId}/feedback
        the updater's execution feedback; when it reports closed+success the
        action is finished and the base poll stops offering it.

Transport trust comes from the network PKI (tools/pki): the server presents a
TLS server certificate and requires a client certificate, both issued by the
same CA, so only a gateway holding a PKI-issued client certificate can poll.
Bundle integrity does not rest on the transport: RAUC verifies the bundle
against its own keyring on the device, so a bundle this server offers but the
keyring does not trust is still refused. The demo shows exactly that.

This is a demo and test aid, not a hawkBit implementation. It keeps one
action in memory, prints every request as a log line, and exits non-zero only
on a real error. References: Eclipse hawkBit DDI API; rauc-hawkbit-updater
manual (rauc.io).

Run (stdlib only, run isolated so the untrusted cwd cannot shadow imports):
    python3 -I tools/ota/hawkbit-mock.py \
        --bundle /path/gateway.raucb --controller gateway-qemu-01 \
        --server-cert server.crt --server-key server.key --ca-cert ca.crt \
        --port 8443
"""
import argparse
import datetime
import hashlib
import http.server
import json
import os
import ssl
import sys
import threading


def digests(path):
    sha1 = hashlib.sha1()
    sha256 = hashlib.sha256()
    md5 = hashlib.md5()
    size = 0
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            size += len(chunk)
            sha1.update(chunk)
            sha256.update(chunk)
            md5.update(chunk)
    return size, sha1.hexdigest(), sha256.hexdigest(), md5.hexdigest()


class State:
    def __init__(self, args):
        self.args = args
        self.tenant = args.tenant
        self.cid = args.controller
        self.bundle = args.bundle
        self.action_id = str(args.action_id)
        self.sm_id = "1"
        self.artifact = os.path.basename(args.bundle)
        self.size, self.sha1, self.sha256, self.md5 = digests(args.bundle)
        # the action is "open" until the updater reports closed+success
        self.finished = False
        self.feedback = []            # every feedback body, for the test to read
        self.lock = threading.Lock()

    def base_url(self):
        scheme = "https"
        return f"/{self.tenant}/controller/v1/{self.cid}"


def log(msg):
    ts = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%f")
    sys.stdout.write(f"{ts}Z hawkbit-mock {msg}\n")
    sys.stdout.flush()


def make_handler(state):
    base = state.base_url()
    deploy_path = f"{base}/deploymentBase/{state.action_id}"
    feedback_path = f"{deploy_path}/feedback"
    artifact_path = (f"{base}/softwaremodules/{state.sm_id}"
                     f"/artifacts/{state.artifact}")

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def _peer(self):
            try:
                cert = self.connection.getpeercert()
                if cert:
                    subj = dict(x[0] for x in cert.get("subject", []))
                    return subj.get("commonName", "?")
            except Exception:
                pass
            return "no-client-cert"

        def _send_json(self, obj, code=200):
            body = json.dumps(obj).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/hal+json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *a):
            pass  # we log our own lines

        def do_GET(self):
            path = self.path.split("?", 1)[0]
            log(f"GET {path} client={self._peer()}")
            if path == base:
                links = {}
                with state.lock:
                    pending = not state.finished
                if pending:
                    links["deploymentBase"] = {
                        "href": f"https://{self.headers.get('Host')}{deploy_path}"}
                self._send_json({
                    "config": {"polling": {"sleep": "00:00:10"}},
                    "_links": links,
                })
            elif path == deploy_path:
                self._send_json({
                    "id": state.action_id,
                    "deployment": {
                        "download": "forced",
                        "update": "forced",
                        "chunks": [{
                            "part": "os",
                            "name": "gateway-rootfs",
                            "version": "m15-ota",
                            "artifacts": [{
                                "filename": state.artifact,
                                "hashes": {"sha1": state.sha1,
                                           "md5": state.md5,
                                           "sha256": state.sha256},
                                "size": state.size,
                                "_links": {
                                    "download": {"href":
                                        f"https://{self.headers.get('Host')}{artifact_path}"},
                                    "download-http": {"href":
                                        f"https://{self.headers.get('Host')}{artifact_path}"},
                                },
                            }],
                        }],
                    },
                })
            elif path == artifact_path:
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(state.size))
                self.end_headers()
                with open(state.bundle, "rb") as f:
                    for chunk in iter(lambda: f.read(1 << 16), b""):
                        self.wfile.write(chunk)
                log(f"served bundle {state.artifact} ({state.size} bytes)")
            else:
                self._send_json({"error": "not found", "path": path}, code=404)

        def do_POST(self):
            path = self.path.split("?", 1)[0]
            length = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(length) if length else b""
            log(f"POST {path} client={self._peer()} body={raw.decode(errors='replace')[:400]}")
            if path == feedback_path:
                try:
                    body = json.loads(raw or b"{}")
                except ValueError:
                    body = {"raw": raw.decode(errors="replace")}
                with state.lock:
                    state.feedback.append(body)
                    status = body.get("status", {})
                    execu = status.get("execution")
                    result = (status.get("result") or {}).get("finished")
                    if execu == "closed":
                        state.finished = (result == "success")
                        log(f"action {state.action_id} closed result={result}")
                self._send_json({"id": state.action_id})
            else:
                self._send_json({"error": "not found", "path": path}, code=404)

    return Handler


def main():
    p = argparse.ArgumentParser(description="minimal hawkBit DDI server for the M15 OTA demo")
    p.add_argument("--bundle", required=True, help="signed RAUC bundle to offer")
    p.add_argument("--controller", required=True, help="target (controller) id to serve")
    p.add_argument("--tenant", default="DEFAULT")
    p.add_argument("--action-id", type=int, default=1)
    p.add_argument("--host", default="0.0.0.0")
    p.add_argument("--port", type=int, default=8443)
    p.add_argument("--server-cert", required=True)
    p.add_argument("--server-key", required=True)
    p.add_argument("--ca-cert", required=True, help="CA that client certs must chain to")
    p.add_argument("--require-client-cert", default="1",
                   help="1 (default) requires mTLS; 0 for a token-only demo")
    p.add_argument("--ready-file", default="",
                   help="touch this path once the socket is listening")
    args = p.parse_args()

    state = State(args)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(args.server_cert, args.server_key)
    ctx.load_verify_locations(args.ca_cert)
    ctx.verify_mode = ssl.CERT_REQUIRED if args.require_client_cert == "1" else ssl.CERT_NONE

    httpd = http.server.ThreadingHTTPServer((args.host, args.port), make_handler(state))
    httpd.socket = ctx.wrap_socket(httpd.socket, server_side=True)
    log(f"listening on {args.host}:{args.port} tenant={state.tenant} controller={state.cid} "
        f"bundle={state.artifact} size={state.size} sha256={state.sha256} "
        f"mtls={'required' if ctx.verify_mode == ssl.CERT_REQUIRED else 'off'}")
    if args.ready_file:
        with open(args.ready_file, "w") as f:
            f.write("ready\n")
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
