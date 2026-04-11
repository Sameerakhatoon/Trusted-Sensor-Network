#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Revoke a gateway certificate and regenerate the CRL (UP-MQ-05).
# The broker must reload to read the new CRL (mosquitto: SIGHUP).
#
#   revoke.sh <pki-dir> <cert>
set -eu
PKI_DIR=${1:?pki dir}; crt=${2:?certificate}
export PKI_DIR
cnf=$(cd "$(dirname "$0")" && pwd)/openssl.cnf
openssl ca -config "$cnf" -revoke "$crt" -crl_reason keyCompromise 2>/dev/null
openssl ca -config "$cnf" -gencrl -out "$PKI_DIR/mqtt-ca/crl.pem" 2>/dev/null
echo "revoked $(openssl x509 -in "$crt" -noout -serial); CRL at $PKI_DIR/mqtt-ca/crl.pem"
