#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Run the Renode Robot suites against the debug firmware build.
#   tools/run_renode_tests.sh [suite.robot ...]
#
# The machine is shared: each suite takes the heavy-work lock on its own
# (BM_HEAVY_LOCK, default /tmp/embedded-heavy.lock; set it empty to skip),
# so other jobs can run between suites. Do not wrap the whole sweep in flock.
# Each suite runs in its own process group under a watchdog
# (BM_SUITE_TIMEOUT_S, default 1200 s); on expiry the whole group, Renode
# included, is stopped and the suite counts as failed. Every suite also has a
# per-test Robot timeout (Test Timeout in its settings). Progress goes,
# line by line, to build/renode/<suite>.log.
set -uo pipefail
cd "$(dirname "$0")/.."
VENV=${BM_RENODE_VENV:-$HOME/.cache/bm-renode-venv}
if [ -d "$VENV" ]; then
    # shellcheck disable=SC1091
    source "$VENV/bin/activate"
fi
export PYTHONPATH="$PWD/tools/bmtool:${PYTHONPATH:-}"
out=build/renode
mkdir -p "$out"
lock=${BM_HEAVY_LOCK-/tmp/embedded-heavy.lock}
# Terminal ports of the node(s): BM_UART_PORT (default 34561) and BM_PORT_B
# (default 34562, the second CAN node), for a host where they are taken.
vars=()
[ -n "${BM_UART_PORT:-}" ] && vars+=(--variable "UART_PORT:${BM_UART_PORT}")
[ -n "${BM_PORT_B:-}" ] && vars+=(--variable "PORT_B:${BM_PORT_B}")
limit=${BM_SUITE_TIMEOUT_S:-1200}
suites=("$@")
if [ ${#suites[@]} -eq 0 ]; then
    mapfile -t suites < <(ls tests/renode/*.robot)
fi

run_suite() {
    local suite=$1 name log pid waited=0 rc
    name=$(basename "$suite" .robot)
    log="$out/$name.log"
    : > "$log"
    # A new session, so the watchdog can stop renode-test and its Renode child together.
    setsid stdbuf -oL -eL renode-test --results-dir "$out/$name" ${vars[@]+"${vars[@]}"} "$suite" > "$log" 2>&1 &
    pid=$!
    while kill -0 "$pid" 2>/dev/null; do
        if [ "$waited" -ge "$limit" ]; then
            echo "run_renode_tests: $name exceeded ${limit} s, stopping its process group" | tee -a "$log"
            kill -TERM -- "-$pid" 2>/dev/null
            sleep 5
            kill -KILL -- "-$pid" 2>/dev/null
            wait "$pid" 2>/dev/null
            return 124
        fi
        sleep 1
        waited=$((waited + 1))
    done
    wait "$pid"
    rc=$?
    return "$rc"
}

fail=0
for suite in "${suites[@]}"; do
    name=$(basename "$suite" .robot)
    if [ -n "$lock" ]; then
        # declare -p copies the array exactly, an empty one included; printf
        # '%q ' with no arguments would print '' and pass renode-test an empty
        # path.
        flock "$lock" bash -c "$(declare -f run_suite); $(declare -p vars); out='$out'; limit='$limit'; run_suite '$suite'"
        rc=$?
    else
        run_suite "$suite"
        rc=$?
    fi
    grep -E 'Finished test|Suite .* (finished|failed)' "$out/$name.log" | sed 's/\x1b\[[0-9;]*m//g'
    if [ "$rc" -ne 0 ]; then
        echo "run_renode_tests: $name failed (exit $rc), see $out/$name.log"
        fail=1
    fi
done
exit "$fail"
