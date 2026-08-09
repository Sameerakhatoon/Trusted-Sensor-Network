#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Mint the TLS material for the M15 OTA demo from the existing network PKI,
# reusing the MQTT CA (tools/pki, ~/.gw-keys/pki/mqtt-ca). No new CA.
#
#   mk-ota-certs.sh <pki-dir> <out-dir> [client-cn]
#
# Produces, in <out-dir>:
#   server.crt, server.key  the hawkBit mock's TLS server identity (serverAuth,
#                           SAN IP:10.0.2.2 and localhost, so it is valid at the
#                           QEMU user-net host address the gateway dials);
#   client.crt, client.key  the gateway's mTLS client identity (clientAuth,
#                           CN gw-XXXXXXXX), provisioned to the guest /data;
#   ca.pem                  the CA chain the mock verifies client certs against
#                           and that the gateway pins the server to.
#
# The MQTT CA's name constraints already permit IP:10.0.2.2 and DNS:localhost
# (tools/pki/openssl.cnf, v3_mqtt_ca), which is why the same CA serves the OTA
# transport. The RAUC bundle keeps its own signature from the RAUC CA; this
# script touches only the transport, never the bundle.
set -eu
pki=${1:?pki dir (e.g. ~/.gw-keys/pki)}
out=${2:?out dir}
cn=${3:-gw-0a7b1c2d}
here=$(cd "$(dirname "$0")/../pki" && pwd)
cnf=$here/openssl.cnf
mca=$pki/mqtt-ca
mkdir -p "$out" "$mca/issued"
[ -f "$mca/mqtt-ca.crt" ] || { echo "no MQTT CA at $mca; run tools/pki/mkca.sh first" >&2; exit 1; }
export PKI_DIR=$pki

# Server identity: reuse the already-issued broker certificate when present
# (serverAuth, SAN IP:10.0.2.2); otherwise issue one with the same profile.
if [ -f "$mca/broker.crt" ] && [ -f "$mca/broker.key" ]; then
	cp "$mca/broker.crt" "$out/server.crt"
	cp "$mca/broker.key" "$out/server.key"
else
	openssl ecparam -name prime256v1 -genkey -noout -out "$out/server.key"
	openssl req -new -key "$out/server.key" -subj "/CN=localhost/O=tsn lab" -out "$out/server.csr"
	openssl ca -batch -config "$cnf" -in "$out/server.csr" -out "$out/server.crt" \
		-days 90 -extensions v3_mqtt_server -notext 2>/dev/null
	rm -f "$out/server.csr"
fi

# Gateway client identity (clientAuth), signed through the policy in sign-csr.sh.
echo "$cn" | grep -Eq '^gw-[0-9a-f]{8}$' || { echo "client CN must match gw-[0-9a-f]{8}" >&2; exit 1; }
openssl ecparam -name prime256v1 -genkey -noout -out "$out/client.key"
openssl req -new -key "$out/client.key" -subj "/CN=$cn/O=tsn lab" -out "$out/client.csr"
sh "$here/../pki/sign-csr.sh" "$pki" "$out/client.csr" "$out/client.crt" 90
rm -f "$out/client.csr"

# CA chain: MQTT CA plus the root, so both ends can build the path.
cat "$mca/mqtt-ca.crt" "$pki/root/root.crt" >"$out/ca.pem"
echo "ota certs in $out (client CN $cn, server reuses broker identity)"
