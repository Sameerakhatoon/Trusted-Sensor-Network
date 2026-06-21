# MQTT uplink: the gateway is a client of a remote broker

The gateway publishes to a broker elsewhere on the network over mutual TLS.
It runs no broker itself: the image has the mosquitto client library
(`libmosquitto`, used by gatewayd) and, since the CVE triage,
not the broker daemon (`# BR2_PACKAGE_MOSQUITTO_BROKER is not set` in
`configs/fragments/common.cfg`). Before that, systemd's preset enabled the
broker on loopback port 1883 without TLS, which nothing used.

## Settings (`/etc/gatewayd/gatewayd.conf`)

| Key | Default | Meaning |
|---|---|---|
| `mqtt` | `no` | the uplink is off until the gateway is enrolled |
| `mqtt_host` | `broker.tsn.lab` | the broker's name (resolved by systemd-resolved, plain DNS) |
| `mqtt_port` | `8883` | MQTT over TLS |
| `mqtt_cn` | `gw-00000001` | the gateway's identity: its client certificate's CN and the topic prefix |
| `mqtt_ca` | `/etc/gatewayd/mqtt-ca.pem` | the CA that signed the broker's certificate (read-only root) |
| `mqtt_cert` | `/data/gatewayd/mqtt.crt` | the gateway's client certificate (enrolment writes it) |
| `mqtt_key` | `/data/gatewayd/mqtt.key` | its private key, created on the gateway by `gwctl pki csr`, never leaves it |

Enrolment: `gwctl pki csr --cn gw-NNNNNNNN` creates the key and a CSR, the
CSR is signed by the lab CA (`tools/pki/sign-csr.sh` on the bench), and
`gwctl pki install <cert> <chain>` puts the certificate in place; then
`mqtt = yes` and a restart of gatewayd. `gwctl pki days` shows how long the
certificate has left.

## What it publishes

All topics are under `tsn/<mqtt_cn>/`:

| Topic | Content | QoS | Retained |
|---|---|---|---|
| `tsn/<cn>/status` | `{"state":"online","version":...}` on connect; the same with `"offline"` as the last will | 1 | yes |
| `tsn/<cn>/node/<n>/telemetry` | node n's latest decoded message, once a second: `{"node":n,"ts":...,"v":{...}}` with `null` for "not available" | 0 | no |
| `tsn/<cn>/events` | node liveness, CAN state and update events | 1 | no |

TLS: mutual, TLS 1.2 at least (1.3 preferred by OpenSSL), the broker's
certificate checked against `mqtt_ca`. Messages are queued in memory while
the broker is unreachable and sent on reconnect; the queue is bounded
(`test_uplink_queue_bound`).

## Tests

- Host: payload formats and the queue bound (`gatewayd/tests/test_core.c`).
- QEMU: T-QEMU-11 needs a broker on the emulated network (a mosquitto
  broker on the build machine, reached through QEMU's user networking);
  pending.
- Bench: T-FI-10 and the MQTT parts of `test/hil/test_rt_debug_mqtt.py`,
  pending hardware.

The M13e whole-system scenarios do not use MQTT: telemetry is checked in
gatewayd's store and journal, so removing the broker from the image does
not touch them.
