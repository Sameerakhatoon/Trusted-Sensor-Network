#!/usr/bin/env bash
# build.sh <preset> [ctest args...]
# Configure, build and test one target with short output: compiler
# diagnostics and the ctest summary only. Used locally and by CI.
set -u
preset=${1:-host}
shift || true
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"
cmake --preset "$preset" >/tmp/ri-cfg-$preset.log 2>&1 || { tail -30 /tmp/ri-cfg-$preset.log; exit 1; }
if ! cmake --build --preset "$preset" -j 6 >/tmp/ri-build-$preset.log 2>&1; then
    grep -E "error|warning|undefined reference|multiple definition" /tmp/ri-build-$preset.log | head -40
    tail -5 /tmp/ri-build-$preset.log
    exit 1
fi
ctest --preset "$preset" "$@" 2>&1 | tail -40
exit "${PIPESTATUS[0]}"
