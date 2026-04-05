#!/usr/bin/env bash
# coverage.sh - T-SA-04: line and branch coverage of the kernel core and the
# protocol services from the host test run (run tools/ci/build.sh host first).
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"
gcovr -r . build/host --filter 'kernel/tk/' --filter 'app/services/' \
      --exclude-unreachable-branches --exclude-throw-branches \
      --exclude-branches-by-pattern '.*(TK_ASSERT|configASSERT).*' \
      --print-summary --fail-under-line "${COV_LINE:-90}" --fail-under-branch "${COV_BRANCH:-80}" \
      --txt build/host/coverage.txt >/dev/null
tail -n 30 build/host/coverage.txt
