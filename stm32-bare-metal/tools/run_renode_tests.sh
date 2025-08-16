#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Run the Renode Robot suites against the debug firmware build.
#   tools/run_renode_tests.sh [suite.robot ...]
set -euo pipefail
cd "$(dirname "$0")/.."
VENV=${BM_RENODE_VENV:-$HOME/.cache/bm-renode-venv}
if [ -d "$VENV" ]; then
    # shellcheck disable=SC1091
    source "$VENV/bin/activate"
fi
export PYTHONPATH="$PWD/tools/bmtool:${PYTHONPATH:-}"
out=build/renode
mkdir -p "$out"
suites=("$@")
if [ ${#suites[@]} -eq 0 ]; then
    mapfile -t suites < <(ls tests/renode/*.robot)
fi
renode-test --results-dir "$out" "${suites[@]}"
