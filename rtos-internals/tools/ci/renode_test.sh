#!/usr/bin/env bash
# renode_test.sh <results-dir> <suite.robot> [renode-test args]
# Runs a Renode Robot suite with the repo's own venv (created on first use
# from Renode's tests/requirements.txt).
set -euo pipefail
venv=${RI_RENODE_VENV:-$HOME/.cache/ri-renode-venv}
if [ ! -x "$venv/bin/python" ]; then
    python3 -m venv "$venv"
    "$venv/bin/pip" -q install -r "$(dirname "$(readlink -f "$(command -v renode)")")/tests/requirements.txt"
fi
# shellcheck disable=SC1091
source "$venv/bin/activate"
out=$1
shift
mkdir -p "$out"
cd "$out"
exec renode-test --results-dir "$out" "$@"
