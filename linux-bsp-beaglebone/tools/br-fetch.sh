#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Fetch and verify the pinned Buildroot release (BSP-BR-01).
#   tools/br-fetch.sh <parent-dir>
set -eu
BR_VERSION=2026.02.3
BR_SHA256=5a59e7501b0b4ec52c41f4bfa79412320e0b37eae5f719605a258e8d0c6fc7fb
dir=${1:?parent dir}
mkdir -p "$dir"
cd "$dir"
tarball=buildroot-$BR_VERSION.tar.xz
[ -f "$tarball" ] || curl -sSfLO "https://buildroot.org/downloads/$tarball"
echo "$BR_SHA256  $tarball" | sha256sum -c -
[ -d "buildroot-$BR_VERSION" ] || tar xf "$tarball"
echo "Buildroot $BR_VERSION in $dir/buildroot-$BR_VERSION"
