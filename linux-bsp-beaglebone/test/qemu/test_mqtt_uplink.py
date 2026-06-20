# SPDX-License-Identifier: Apache-2.0
"""T-QEMU-11: the MQTT uplink end to end in emulation.

A throwaway mosquitto broker on the build machine, with a CA, a server
certificate and a client certificate generated into a temp directory by
the test, listens on 127.0.0.1:8883 for mutual TLS only. The QEMU gateway
reaches it as 10.0.2.2 (QEMU user networking). The gateway's SD copy gets
the CA in /etc/gatewayd/mqtt-ca.pem, the client certificate and key in
/data/gatewayd (owned by the gatewayd user) and mqtt = yes; the image
itself is unchanged. node_sim in the guest sends node 1's telemetry on can1,
with ENV humidity "not available". A host subscriber (paho, also with a
client certificate) asserts the status message and the telemetry topics
and payloads, including null for the not-available value.

Needs /usr/sbin/mosquitto, the openssl tool and paho on the host; skipped
otherwise.
"""
import json
import os
import pathlib
import shutil
import socket
import subprocess
import time

import pytest

from gwqemu import Gateway, copy_sd, debugfs, read_file

pytestmark = [pytest.mark.qemu, pytest.mark.slow]

CN = "gw-qemu11"
PORT = int(os.environ.get("GW_MQTT_TEST_PORT", "8883"))


def sh(*args, cwd):
    subprocess.run(list(args), cwd=cwd, check=True, capture_output=True)


def make_pki(d):
    """A test CA, a server certificate for 10.0.2.2 and 127.0.0.1, and two
    client certificates (the gateway and the host subscriber)."""
    sh("openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
       "-nodes", "-keyout", "ca.key", "-out", "ca.pem", "-days", "2", "-subj", "/CN=T-QEMU-11 CA",
       cwd=d)
    (d / "san.cnf").write_text("subjectAltName=IP:10.0.2.2,IP:127.0.0.1,DNS:localhost\n")
    for name, cn, ext in (("server", "broker", "san.cnf"), ("gateway", CN, None), ("sub", "subscriber", None)):
        sh("openssl", "req", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes",
           "-keyout", name + ".key", "-out", name + ".csr", "-subj", "/CN=" + cn, cwd=d)
        args = ["openssl", "x509", "-req", "-in", name + ".csr", "-CA", "ca.pem", "-CAkey", "ca.key",
                "-CAcreateserial", "-out", name + ".crt", "-days", "2"]
        if ext:
            args += ["-extfile", ext]
        sh(*args, cwd=d)


@pytest.fixture
def broker(tmp_path):
    if not (shutil.which("mosquitto") or os.path.exists("/usr/sbin/mosquitto")) or not shutil.which("openssl"):
        pytest.skip("mosquitto or openssl missing on the host")
    pytest.importorskip("paho.mqtt.client")
    with socket.socket() as s:
        if s.connect_ex(("127.0.0.1", PORT)) == 0:
            pytest.skip(f"port {PORT} is in use on the host")
    d = tmp_path / "pki"
    d.mkdir()
    make_pki(d)
    conf = tmp_path / "mosquitto.conf"
    conf.write_text(f"""listener {PORT} 127.0.0.1
cafile {d}/ca.pem
certfile {d}/server.crt
keyfile {d}/server.key
require_certificate true
use_identity_as_username true
allow_anonymous false
persistence false
""")
    log = open(tmp_path / "mosquitto.log", "w")
    exe = shutil.which("mosquitto") or "/usr/sbin/mosquitto"
    p = subprocess.Popen([exe, "-c", str(conf), "-v"], stdout=log, stderr=log)
    time.sleep(1)
    assert p.poll() is None, (tmp_path / "mosquitto.log").read_text()
    yield d
    p.terminate()
    p.wait(10)


def prepare_sd(images, work, pki):
    sd = copy_sd(images, work / "sdcard.img")
    passwd = read_file(sd, 2, "/etc/passwd").decode()
    uid, gid = next((int(f[2]), int(f[3])) for f in (l.split(":") for l in passwd.splitlines())
                    if f[0] == "gatewayd")
    conf = read_file(sd, 2, "/etc/gatewayd/gatewayd.conf").decode().splitlines()
    keep = [l for l in conf if not l.startswith(("mqtt =", "mqtt_host", "mqtt_port", "mqtt_cn"))]
    keep += ["mqtt = yes", "mqtt_host = 10.0.2.2", f"mqtt_port = {PORT}", f"mqtt_cn = {CN}"]
    (work / "gatewayd.conf").write_text("\n".join(keep) + "\n")
    for part in (2, 3):
        debugfs(sd, part, ["rm /etc/gatewayd/gatewayd.conf", f"write {work}/gatewayd.conf /etc/gatewayd/gatewayd.conf",
                           "rm /etc/gatewayd/mqtt-ca.pem", f"write {pki}/ca.pem /etc/gatewayd/mqtt-ca.pem"])
    cmds = ["mkdir gatewayd", f"sif gatewayd uid {uid}", f"sif gatewayd gid {gid}",
            "sif gatewayd mode 040750",
            f"write {pki}/gateway.crt gatewayd/mqtt.crt", f"write {pki}/gateway.key gatewayd/mqtt.key"]
    for f in ("mqtt.crt", "mqtt.key"):
        cmds += [f"sif gatewayd/{f} uid {uid}", f"sif gatewayd/{f} gid {gid}", f"sif gatewayd/{f} mode 0100600"]
    debugfs(sd, 4, cmds)
    return sd


def test_qemu11_mqtt_uplink_end_to_end(images, tmp_path, logdir, broker):
    import paho.mqtt.client as mqtt

    got = []
    sub = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="t-qemu-11")
    sub.tls_set(ca_certs=str(broker / "ca.pem"), certfile=str(broker / "sub.crt"),
                keyfile=str(broker / "sub.key"))
    sub.on_message = lambda c, u, m: got.append((m.topic, m.payload.decode(errors="replace"), m.retain))
    sub.on_connect = lambda c, u, f, rc, p: c.subscribe(f"tsn/{CN}/#", qos=1)
    sub.connect("127.0.0.1", PORT)
    sub.loop_start()
    sd = prepare_sd(images, tmp_path, broker)
    try:
        with Gateway(images, sd=sd, log=str(logdir / "t-qemu-11.console.log")) as gw:
            gw.wait_login()
            gw.ok("python3 /usr/libexec/gw-test/node_sim.py --iface can1 --nodes 1 --env-na "
                  ">/tmp/node_sim.log 2>&1 &")
            end = time.time() + 600
            while time.time() < end:
                if any(t.endswith("/node/1/telemetry") and '"humidity":null' in p for t, p, _ in got):
                    break
                time.sleep(5)
            status = [json.loads(p) for t, p, _ in got if t == f"tsn/{CN}/status"]
            tele = [json.loads(p) for t, p, _ in got if t == f"tsn/{CN}/node/1/telemetry"]
            assert status and status[-1]["state"] == "online", got[:5]
            env = [m for m in tele if "humidity" in m.get("v", {})]
            assert env, [t for t, _, _ in got][:20]
            v = env[-1]["v"]
            assert v["humidity"] is None, v                 # not available -> null
            assert abs(v["temperature"] - 23.45) < 1e-6, v
            assert env[-1]["node"] == 1 and env[-1]["ts"] > 1_700_000_000, env[-1]
            assert any("NODE_STATUS" in json.dumps(m) or "node_state" in m.get("v", {}) for m in tele), tele[:3]
            gw.ok("gwctl status | grep -q '\"mqtt\":\"connected\"'")
    finally:
        sub.loop_stop()
        sub.disconnect()
