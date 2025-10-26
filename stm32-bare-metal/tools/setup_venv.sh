#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Create or update the Python environment the Renode suites run in.
#   tools/setup_venv.sh [DIR]
#
# DIR defaults to BM_RENODE_VENV, or ~/.cache/bm-renode-venv, the path
# tools/run_renode_tests.sh activates. It installs tools/requirements.txt
# (bmtool, the host checks, gcovr) and, when renode-test is on PATH, the
# Robot Framework requirements that ship with Renode in tests/requirements.txt.
# docker/Dockerfile builds /opt/venv the same way, and CI calls this script.
# Running it again only installs what is missing.
set -euo pipefail
cd "$(dirname "$0")/.."
VENV=${1:-${BM_RENODE_VENV:-$HOME/.cache/bm-renode-venv}}
if [ ! -x "$VENV/bin/python3" ]; then
    python3 -m venv "$VENV"
fi
"$VENV/bin/python3" -m pip install --quiet --disable-pip-version-check -r tools/requirements.txt
renode_reqs=""
if rt=$(command -v renode-test); then
    renode_reqs="$(dirname "$(readlink -f "$rt")")/tests/requirements.txt"
fi
if [ -n "$renode_reqs" ] && [ -f "$renode_reqs" ]; then
    "$VENV/bin/python3" -m pip install --quiet --disable-pip-version-check -r "$renode_reqs"
    echo "setup_venv: $VENV has tools/requirements.txt and $renode_reqs"
else
    echo "setup_venv: $VENV has tools/requirements.txt; renode-test not found, so no Robot Framework"
fi
