#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Everything that must pass before a tag, in one run: the four firmware
# presets, host unit tests, Python and hardware tests (the latter skipped
# without a bench), the format, FIH, symbol and traceability checks, the
# reproducible-build check, and every Renode suite. Builds take the shared
# heavy-job lock; the long single-threaded runs do not.
# Usage: scripts/release-check.sh 2>&1 | tee build/release-check.log
set -uo pipefail
cd "$(dirname "$0")/.."
if [ -f .venv/bin/activate ]; then
    # shellcheck disable=SC1091
    source .venv/bin/activate
fi
fail=0
step() { echo "== $*"; }
lock() { flock /tmp/embedded-heavy.lock nice -n 10 "$@"; }

step build
for p in host-test fw-dev fw-prod fw-em05 fw-hil; do
    cmake --preset "$p" >/dev/null && lock cmake --build --preset "$p" -j 4 >/dev/null || { echo "build $p FAILED"; fail=1; }
done
step unit tests
ctest --preset host-test 2>&1 | grep "tests passed"
[ "${PIPESTATUS[0]}" -eq 0 ] || fail=1
step python and hardware tests
# The exit status is py-test.sh's, not tail's: until 0.2.3 a failing
# Python test still let the release check pass.
bash scripts/py-test.sh 2>&1 | tail -4
[ "${PIPESTATUS[0]}" -eq 0 ] || fail=1
step ci checks
# CI-01: until 0.2.3 only the GitHub workflow ran it, and the tree had
# drifted 507 violations from .clang-format without anyone seeing it.
bash scripts/format-check.sh || fail=1
python3 tools/ci/fih_check.py build/fw-prod/firmware/bootloader.elf || fail=1
# CI-04 (SB-SIZE-01): until v0.2.2 only the GitHub workflow ran it, and two
# releases went out over the gate without anyone seeing it.
python3 tools/ci/size_report.py build/fw-prod/firmware/bootloader.map --limit 30720 --top 0 | tail -1
[ "${PIPESTATUS[0]}" -eq 0 ] || fail=1
bash scripts/ci-symbols.sh build/fw-dev/firmware/bootloader.elf || fail=1
bash scripts/ci-keys.sh || fail=1
python3 tools/trace/check_trace.py || fail=1
lock bash scripts/ci-repro.sh || fail=1
step renode
# One renode-test invocation per suite (see scripts/renode-test.sh). On a
# fresh clone nothing has created build/renode yet.
mkdir -p build/renode
: > build/renode/summary.txt
for s in test/renode/*.robot; do
    nice -n 10 renode-test --results-dir build/renode "$s" 2>&1 | grep -E "Finished test|Tests finished|║" | tee -a build/renode/summary.txt
    # A Renode crash exits non-zero without a "status failed" line.
    if [ "${PIPESTATUS[0]}" -ne 0 ]; then
        echo "renode-test $s FAILED" | tee -a build/renode/summary.txt
        fail=1
    fi
done
grep -q "status .*failed" build/renode/summary.txt && fail=1
[ "$fail" -eq 0 ] && echo "RELEASE CHECK OK" || echo "RELEASE CHECK FAILED"
exit "$fail"
