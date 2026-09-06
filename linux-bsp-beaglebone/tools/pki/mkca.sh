#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Build the gateway's private PKI in <pki-dir> (never inside the repo):
#
#   root/       offline root CA, ECDSA P-384 (VB-FIT-06)
#   rauc-ca/    RAUC CA, ECDSA P-256, and one bundle signing leaf
#   mqtt-ca/    MQTT CA, ECDSA P-256, with a CA database for revocation,
#               plus the broker's server certificate
#
#   mkca.sh <pki-dir>
#
# Re-running is safe: existing keys are kept. The FIT key from
# mk-fit-key.sh is certified by the root for record keeping when present
# (U-Boot itself trusts only the raw public key in its control DTB).
set -eu

PKI_DIR=${1:?pki dir}
export PKI_DIR
cnf=$(cd "$(dirname "$0")" && pwd)/openssl.cnf
umask 077
mkdir -p "$PKI_DIR/root" "$PKI_DIR/rauc-ca" "$PKI_DIR/mqtt-ca/issued"

eckey() { [ -f "$2" ] || openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:"$1" -out "$2"; }

# Root CA
eckey P-384 "$PKI_DIR/root/root.key"
[ -f "$PKI_DIR/root/root.crt" ] || openssl req -new -x509 -config "$cnf" \
	-key "$PKI_DIR/root/root.key" -subj "/CN=TSN Gateway Root CA/O=tsn lab" \
	-days 7300 -sha384 -extensions v3_root -out "$PKI_DIR/root/root.crt"

issue() { # key subject ext days out issuer-crt issuer-key
	openssl req -new -config "$cnf" -key "$1" -subj "$2" -out "$5.csr"
	openssl x509 -req -in "$5.csr" -CA "$6" -CAkey "$7" -CAcreateserial \
		-extfile "$cnf" -extensions "$3" -days "$4" -sha256 -out "$5"
	rm -f "$5.csr"
}

# RAUC CA and its signing leaf
eckey P-256 "$PKI_DIR/rauc-ca/rauc-ca.key"
[ -f "$PKI_DIR/rauc-ca/rauc-ca.crt" ] || issue "$PKI_DIR/rauc-ca/rauc-ca.key" \
	"/CN=TSN RAUC CA/O=tsn lab" v3_rauc_ca 3650 "$PKI_DIR/rauc-ca/rauc-ca.crt" \
	"$PKI_DIR/root/root.crt" "$PKI_DIR/root/root.key"
eckey P-256 "$PKI_DIR/rauc-ca/signing.key"
# A leaf issued before emailProtection was added to v3_rauc_leaf cannot sign
# a bundle ("unsuitable certificate purpose"): keep the key, reissue the
# certificate, and keep the old one next to it for the record.
if [ -f "$PKI_DIR/rauc-ca/signing.crt" ] &&
	! openssl x509 -in "$PKI_DIR/rauc-ca/signing.crt" -noout -ext extendedKeyUsage 2>/dev/null |
	grep -q "E-mail Protection"; then
	echo "mkca: signing.crt lacks emailProtection, reissuing it" >&2
	mv -f "$PKI_DIR/rauc-ca/signing.crt" "$PKI_DIR/rauc-ca/signing.crt.old"
fi
[ -f "$PKI_DIR/rauc-ca/signing.crt" ] || issue "$PKI_DIR/rauc-ca/signing.key" \
	"/CN=TSN RAUC bundle signing 1/O=tsn lab" v3_rauc_leaf 365 \
	"$PKI_DIR/rauc-ca/signing.crt" "$PKI_DIR/rauc-ca/rauc-ca.crt" "$PKI_DIR/rauc-ca/rauc-ca.key"
# The keyring holds the RAUC CA and the root, so a bundle chains
# leaf -> RAUC CA -> root.
cat "$PKI_DIR/rauc-ca/rauc-ca.crt" "$PKI_DIR/root/root.crt" >"$PKI_DIR/rauc-ca/keyring.pem"

# MQTT CA with a database for openssl ca (revocation and CRLs)
eckey P-256 "$PKI_DIR/mqtt-ca/mqtt-ca.key"
[ -f "$PKI_DIR/mqtt-ca/mqtt-ca.crt" ] || issue "$PKI_DIR/mqtt-ca/mqtt-ca.key" \
	"/CN=TSN MQTT CA/O=tsn lab" v3_mqtt_ca 3650 "$PKI_DIR/mqtt-ca/mqtt-ca.crt" \
	"$PKI_DIR/root/root.crt" "$PKI_DIR/root/root.key"
[ -f "$PKI_DIR/mqtt-ca/index.txt" ] || : >"$PKI_DIR/mqtt-ca/index.txt"
[ -f "$PKI_DIR/mqtt-ca/serial" ] || echo 1000 >"$PKI_DIR/mqtt-ca/serial"
[ -f "$PKI_DIR/mqtt-ca/crlnumber" ] || echo 01 >"$PKI_DIR/mqtt-ca/crlnumber"
cat "$PKI_DIR/mqtt-ca/mqtt-ca.crt" "$PKI_DIR/root/root.crt" >"$PKI_DIR/mqtt-ca/chain.pem"
eckey P-256 "$PKI_DIR/mqtt-ca/broker.key"
[ -f "$PKI_DIR/mqtt-ca/broker.crt" ] || issue "$PKI_DIR/mqtt-ca/broker.key" \
	"/CN=broker.tsn.lab/O=tsn lab" v3_mqtt_server 365 "$PKI_DIR/mqtt-ca/broker.crt" \
	"$PKI_DIR/mqtt-ca/mqtt-ca.crt" "$PKI_DIR/mqtt-ca/mqtt-ca.key"
[ -f "$PKI_DIR/mqtt-ca/crl.pem" ] || openssl ca -config "$cnf" -gencrl -out "$PKI_DIR/mqtt-ca/crl.pem" 2>/dev/null

# Record certificate for the FIT key, if one exists next to this PKI
fit=$(dirname "$PKI_DIR")/fit
for k in "$fit"/*.key; do
	[ -f "$k" ] || continue
	n=$(basename "$k" .key)
	[ -f "$fit/$n.root-cert.pem" ] || issue "$k" "/CN=$n/O=tsn lab FIT" \
		v3_fit_record 3650 "$fit/$n.root-cert.pem" \
		"$PKI_DIR/root/root.crt" "$PKI_DIR/root/root.key"
done

chmod 0644 "$PKI_DIR"/*/*.crt "$PKI_DIR"/*/*.pem 2>/dev/null || true
echo "PKI ready in $PKI_DIR"
