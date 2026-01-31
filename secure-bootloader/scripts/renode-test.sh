#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# CI-10: build the dev firmware and run the Renode Robot suites.
#   scripts/renode-test.sh [suite.robot ...]
set -euo pipefail
cd "$(dirname "$0")/.."
if [ -f .venv/bin/activate ]; then
    # shellcheck disable=SC1091
    source .venv/bin/activate
fi
cmake --preset fw-dev >/dev/null
nice -n 10 cmake --build --preset fw-dev -j 4 >/dev/null
# EM-05 runs the 4-record test build.
cmake --preset fw-em05 >/dev/null
nice -n 10 cmake --build --preset fw-em05 -j 4 >/dev/null
out=build/renode
mkdir -p "$out"
suites=("$@")
if [ ${#suites[@]} -eq 0 ]; then
    mapfile -t suites < <(ls test/renode/*.robot)
fi
# One renode-test invocation per suite: renode-test shares one Renode process
# across the suites it is given, and a second SocketCAN bridge in the same
# process (EM-08 then EM-15) takes Renode down (docs/emulator-vs-hardware.md).
status=0
for s in "${suites[@]}"; do
    renode-test --results-dir "$out" "$s" || status=1
done
exit "$status"
