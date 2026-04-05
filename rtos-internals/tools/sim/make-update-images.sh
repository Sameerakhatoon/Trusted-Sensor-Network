#!/usr/bin/env bash
# make-update-images.sh [--out DIR] [--floor N]
#
# Signed node images for update tests (M13e), from the slot builds in
# build/stm32f407/app, with repo 2's tsnsign and dev image key (the key the
# dev bootloader built by tools/ci/repo2_boot.sh trusts). The node starts on
# slot A at version 0.2.0+1, security counter 1 (node_slotA.tsn).
#
#   node_slotA_v3.tsn      slot A, 0.3.0+3, counter 3   valid update for slot A
#   node_slotB_v3.tsn      slot B, 0.3.0+3, counter 3   valid update for slot B
#   node_slotB_badsig.tsn  node_slotB_v3.tsn with one bit of the Ed25519
#                          signature flipped: refused with IMG_SIG (0x12)
#   node_slotB_rollback.tsn slot B, 0.1.0+0, counter 0  below the floor:
#                          refused with COUNTER_LOW (0x09)
#
# Each image is checked with tsnsign verify against the dev roots before the
# script prints it; a line per image: "IMAGE <path> slot <s> version <v>
# counter <c> expect <reason>". Exits non-zero if any check disagrees.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
out=$root/build/sim-images
floor=1
while [ $# -gt 0 ]; do
    case $1 in
        --out) out=$2; shift 2 ;;
        --floor) floor=$2; shift 2 ;;
        -h|--help) sed -n '2,22p' "$0"; exit 0 ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
done
sb=$root/third_party/secure-bootloader
app=$root/build/stm32f407/app
py=${TSN_PYTHON:-$HOME/embedded/.venv/bin/python}
for f in node_slotA.elf node_slotB.elf; do
    [ -f "$app/$f" ] || { echo "missing $app/$f: run tools/ci/build.sh stm32f407" >&2; exit 1; }
done
mkdir -p "$out"
tsn() { PYTHONPATH=$sb/tools/tsnsign "$py" -m tsnsign "$@"; }
key=$sb/keys/dev/dev-image-k1

sign() { # slot elf version counter out
    tsn sign --key "$key.pem" --cert "$key.kcrt" --slot "$1" --version "$3" --counter "$4" \
        --trial-deadline 120 --in "$2" --out "$5" --log "$out/signing-log.jsonl" >/dev/null
}

check() { # file slot expected-reason version counter
    local got
    got=$(tsn verify --roots "$sb/keys/dev/roots.json" --in "$1" --slot "$2" --floor "$floor" --json \
          | "$py" -c 'import json,sys; print(json.load(sys.stdin).get("name","?"))') || true
    if [ "$got" != "$3" ]; then
        echo "CHECK FAILED $1: tsnsign verify says $got, expected $3" >&2
        exit 1
    fi
    echo "IMAGE $1 slot $2 version $4 counter $5 expect $3"
}

sign A "$app/node_slotA.elf" 0.3.0+3 3 "$out/node_slotA_v3.tsn"
sign B "$app/node_slotB.elf" 0.3.0+3 3 "$out/node_slotB_v3.tsn"
sign B "$app/node_slotB.elf" 0.1.0+0 0 "$out/node_slotB_rollback.tsn"
# The Ed25519 signature is the last TLV of the unprotected area, so the last
# 64 bytes of the file: flip one bit of its final byte.
"$py" - "$out/node_slotB_v3.tsn" "$out/node_slotB_badsig.tsn" <<'PY'
import sys
b = bytearray(open(sys.argv[1], "rb").read())
b[-1] ^= 0x01
open(sys.argv[2], "wb").write(b)
PY

check "$out/node_slotA_v3.tsn" A OK 0.3.0+3 3
check "$out/node_slotB_v3.tsn" B OK 0.3.0+3 3
check "$out/node_slotB_badsig.tsn" B IMG_SIG 0.3.0+3 3
check "$out/node_slotB_rollback.tsn" B COUNTER_LOW 0.1.0+0 0
