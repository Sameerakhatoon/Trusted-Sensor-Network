#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# UT-PROTO-03: fuzz the protocol decoder under ASan and UBSan.
#   tools/fuzz.sh [N]   N inputs (default 100000; nightly runs 10000000)
set -euo pipefail
cd "$(dirname "$0")/.."
N=${1:-100000}
if [ ! -d build/host ]; then
    cmake --preset host >/dev/null
fi
nice -n 10 cmake --build build/host --target fuzz_proto -j6 >/dev/null
build/host/tests/host/fuzz_proto "$N"
