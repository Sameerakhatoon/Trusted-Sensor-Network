#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# CI-02 symbol checks on a dev bootloader ELF (SB-CTR-07, SB-KEY-02):
#   1. no OTP write path: a dev build must never program OTP, so the OTP
#      programming routine and its interface must not be linked at all;
#   2. no private key material: none of the committed dev private keys (the
#      32-byte Ed25519 seeds in keys/dev/*.pem) appears in the image bytes.
# Usage: scripts/ci-symbols.sh build/fw-dev/firmware/bootloader.elf
set -euo pipefail
cd "$(dirname "$0")/.."
elf="${1:-build/fw-dev/firmware/bootloader.elf}"
fail=0
syms=$(arm-none-eabi-nm "$elf")
for s in otp_program hal_otp_if k_otp; do
    if grep -qw "$s" <<<"$syms"; then
        echo "CI-02 FAIL: $s is linked into $elf (OTP write path in a dev image)"
        fail=1
    fi
done
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT
arm-none-eabi-objcopy -O binary "$elf" "$bin"
if ! python3 - "$bin" keys/dev/*.pem <<'EOF'
import sys
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

image = open(sys.argv[1], "rb").read()
bad = 0
for pem in sys.argv[2:]:
    key = serialization.load_pem_private_key(open(pem, "rb").read(), password=None)
    assert isinstance(key, Ed25519PrivateKey)
    seed = key.private_bytes(serialization.Encoding.Raw, serialization.PrivateFormat.Raw,
                             serialization.NoEncryption())
    if seed in image or seed[:16] in image:
        print(f"CI-02 FAIL: private key material from {pem} found in the image")
        bad = 1
sys.exit(bad)
EOF
then
    fail=1
fi
[ "$fail" -eq 0 ] && echo "CI-02 OK: no OTP write path, no private key bytes in $elf"
exit "$fail"
