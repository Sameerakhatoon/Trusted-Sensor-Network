#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Regenerate the DEV-INSECURE key hierarchy. These keys are committed on
# purpose and are public: every certificate carries the DEV flag, so a
# production build refuses them (SB-KEY-03). Running this changes the
# keys, the C root table and every shared vector; do it only on purpose.
set -euo pipefail
cd "$(dirname "$0")"
TS="python3 -m tsnsign"
export PYTHONPATH=../../tools/tsnsign
for i in 0 1 2; do
    $TS keygen --type root --dev --out dev-root$i.pem
done
$TS keygen --type image --dev --out dev-image-k1.pem
$TS keygen --type image --dev --out dev-image-k2.pem
$TS keygen --type diag --dev --out dev-diag-d1.pem
$TS roots --dev --pub dev-root0.pub --pub dev-root1.pub --pub dev-root2.pub \
    --out roots.json --c-out ../../lib/keys/root_keys_dev.c
$TS cert --root dev-root0.pem --root-index 0 --pub dev-image-k1.pub --serial 1 \
    --usage app,golden --dev --out dev-image-k1.kcrt
$TS cert --root dev-root1.pem --root-index 1 --pub dev-image-k2.pub --serial 2 \
    --usage app --dev --out dev-image-k2-r1.kcrt
$TS cert --root dev-root0.pem --root-index 0 --pub dev-diag-d1.pub --serial 9 \
    --usage diag --dev --out dev-diag-d1.kcrt
