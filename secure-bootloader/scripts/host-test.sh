#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Configure, build and run the host unit tests. Usage:
#   scripts/host-test.sh [preset]     preset: host-test (default), host-asan, host-cov
set -euo pipefail
cd "$(dirname "$0")/.."
preset="${1:-host-test}"
cmake --preset "$preset" >/dev/null
nice -n 10 cmake --build --preset "$preset" -j 4
ctest --preset "$preset" --output-on-failure
