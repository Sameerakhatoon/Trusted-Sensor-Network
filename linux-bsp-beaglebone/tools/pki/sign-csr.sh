#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Sign a gateway's MQTT CSR (UP-MQ-03, UP-MQ-04).
#
#   sign-csr.sh <pki-dir> <csr> <cert-out> [days]
#
# Policy, enforced here rather than trusted from the CSR:
#   - CN must match gw-[0-9a-f]{8}
#   - the key must be ECDSA P-256
#   - EKU clientAuth only, 90 days unless told otherwise
# The certificate is recorded in the CA database so revoke.sh can revoke it.
set -eu
PKI_DIR=${1:?pki dir}; csr=${2:?csr}; out=${3:?cert out}; days=${4:-90}
export PKI_DIR
cnf=$(cd "$(dirname "$0")" && pwd)/openssl.cnf

openssl req -in "$csr" -noout -verify 2>/dev/null || { echo "CSR signature bad" >&2; exit 1; }
cn=$(openssl req -in "$csr" -noout -subject -nameopt multiline | sed -n 's/^ *commonName *= *//p')
echo "$cn" | grep -Eq '^gw-[0-9a-f]{8}$' || { echo "refused: CN '$cn' does not match gw-[0-9a-f]{8}" >&2; exit 1; }
openssl req -in "$csr" -noout -text | grep -q 'NIST CURVE: P-256' || { echo "refused: key is not ECDSA P-256" >&2; exit 1; }

openssl ca -batch -config "$cnf" -in "$csr" -out "$out" -days "$days" \
	-extensions v3_mqtt_client -notext -subj "/CN=$cn/O=tsn lab" 2>/dev/null
echo "issued $out for $cn, $days days"
