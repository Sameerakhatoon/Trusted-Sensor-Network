#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# BLD-REPRO-01: build the release images twice from copies of the tree in two
# different directories, at different times, and compare every .bin and GNU
# build ID (BM-BLD-04). -ffile-prefix-map strips both paths from the debug
# information, and SOURCE_DATE_EPOCH comes from the commit.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$(pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
for n in a b; do
    mkdir -p "$work/$n/tree-$n"
    git -C "$root" archive HEAD | tar -x -C "$work/$n/tree-$n"
    cp -r "$root/.git" "$work/$n/tree-$n/.git"
    (cd "$work/$n/tree-$n" && git checkout -q -- . && cmake --preset fw-release > /dev/null &&
        cmake --build build/fw-release -j4 > /dev/null)
    sleep 2
done
fail=0
for bin in "$work"/a/tree-a/build/fw-release/apps/*.bin; do
    name=$(basename "$bin")
    other="$work/b/tree-b/build/fw-release/apps/$name"
    ha=$(sha256sum < "$bin" | cut -c1-16)
    hb=$(sha256sum < "$other" | cut -c1-16)
    ia=$(arm-none-eabi-readelf -n "${bin%.bin}.elf" | awk '/Build ID/ {print $3}')
    ib=$(arm-none-eabi-readelf -n "${other%.bin}.elf" | awk '/Build ID/ {print $3}')
    if [ "$ha" = "$hb" ] && [ "$ia" = "$ib" ]; then
        echo "BLD-REPRO-01: $name identical (sha256 $ha..., build ID $ia)"
    else
        echo "BLD-REPRO-01: $name DIFFERS (sha256 $ha vs $hb, build ID $ia vs $ib)"
        fail=1
    fi
done
exit $fail
