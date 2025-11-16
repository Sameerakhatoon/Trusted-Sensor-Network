#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Python tests (tsnsign, differential, host-side tester), plus ruff and mypy.
set -euo pipefail
cd "$(dirname "$0")/.."
PY=.venv/bin/python
cmake --preset host-test >/dev/null
cmake --build --preset host-test --target tsn_host >/dev/null
$PY -m ruff check tools test/py
$PY -m mypy --strict tools/tsnsign/tsnsign
$PY -m pytest -q test/py "$@"
