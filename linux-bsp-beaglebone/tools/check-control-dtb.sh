#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# T-CI-06: the BUILT U-Boot control DTB holds the FIT public key with
# required = "conf". Checking the source .dtsi is not enough: a control DTB
# without any /signature node makes U-Boot verify nothing at all
# (fit_config_verify_required_keys finds no required key and succeeds).
#
#   tools/check-control-dtb.sh <u-boot.dtb> [key-name]
set -eu
dtb=${1:?u-boot.dtb}
key=${2:-gw-fit-2026}
node=/signature/key-$key
fdtget -l "$dtb" /signature | grep -qx "key-$key" || { echo "no $node in $dtb" >&2; exit 1; }
req=$(fdtget "$dtb" "$node" required)
algo=$(fdtget "$dtb" "$node" algo)
bits=$(fdtget "$dtb" "$node" rsa,num-bits)
[ "$req" = conf ] || { echo "$node required=$req, want conf" >&2; exit 1; }
[ "$algo" = sha256,rsa3072 ] || { echo "$node algo=$algo" >&2; exit 1; }
[ "$bits" = 3072 ] || { echo "$node is $bits bits" >&2; exit 1; }
echo "T-CI-06 ok: $dtb has $node, required=conf, $algo"
