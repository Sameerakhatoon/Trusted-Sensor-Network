#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# CI-08 reproducible build (SB-TOOL-08, TH-22): the production bootloader is
# built twice from scratch, in two different directories, and the flashed
# bytes (bootloader.bin) must be identical. The .bin carries no debug
# information, so the differing build directories must not change it.
# Usage: scripts/ci-repro.sh [preset]   (default fw-prod)
set -euo pipefail
cd "$(dirname "$0")/.."
preset="${1:-fw-prod}"
sums=()
for n in 1 2; do
    dir=$(mktemp -d "/tmp/tsn-repro-$n-XXXX")
    cmake --preset "$preset" -B "$dir" >/dev/null
    nice -n 10 cmake --build "$dir" -j 4 --target bootloader >/dev/null
    sums+=("$(sha256sum "$dir/firmware/bootloader.bin" | cut -d' ' -f1)")
    echo "build $n: ${sums[-1]}"
    rm -rf "$dir"
done
if [ "${sums[0]}" != "${sums[1]}" ]; then
    echo "CI-08 FAIL: two builds of $preset differ"
    exit 1
fi
echo "CI-08 OK: $preset bootloader.bin reproducible (${sums[0]})"
