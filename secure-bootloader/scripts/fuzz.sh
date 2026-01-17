#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Build the libFuzzer targets with clang, ASan and UBSan and run each for
# a fixed time. Usage: scripts/fuzz.sh [seconds per target] [jobs]
#   CI smoke: 60 s per target. Before a release: 28800 (8 hours).
# Seed corpora come from test/fuzz/seeds/<target>/ (generated valid
# inputs); new corpus entries go to build/host-fuzz/corpus/<target>/ and
# the per-target logs to build/host-fuzz/logs/<target>.log. The logs
# committed under test/fuzz/logs/ are the recorded release runs (CI-06
# evidence) and are left untouched, so a run never dirties the tree.
set -euo pipefail
cd "$(dirname "$0")/.."
secs="${1:-60}"
jobs="${2:-1}"
cmake --preset host-fuzz >/dev/null
nice -n 10 cmake --build --preset host-fuzz -j 4 --target fuzz_all
logs=build/host-fuzz/logs
mkdir -p "$logs"
status=0
for t in build/host-fuzz/test/fz*; do
    name=$(basename "$t")
    corpus=build/host-fuzz/corpus/$name
    mkdir -p "$corpus"
    seeds=test/fuzz/seeds/$name
    [ -d "$seeds" ] || seeds=""
    log=$logs/$name.log
    echo "== $name for ${secs}s"
    if ! nice -n 10 "$t" -max_total_time="$secs" -jobs="$jobs" -workers="$jobs" \
        -print_final_stats=1 "$corpus" $seeds >"$log" 2>&1; then
        echo "   FAILED, see $log"
        status=1
    fi
    grep -E "stat::number_of_executed_units|Done [0-9]+ runs|ERROR" "$log" | tail -2 | sed 's/^/   /'
done
exit $status
