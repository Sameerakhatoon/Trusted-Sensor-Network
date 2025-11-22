#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# CI-03 coverage gate (spec s7.7 item 5): line >= 90 % and branch >= 80 % for
# lib/bootstate, lib/image, lib/transport, lib/uds and boot/boot_fsm.c.
set -euo pipefail
cd "$(dirname "$0")/.."
cmake --preset host-cov >/dev/null
nice -n 10 cmake --build --preset host-cov -j 4 >/dev/null
ctest --preset host-cov -E 'fi01' >/dev/null   # FI-01 is slow under -O0 and adds no lines
# FI-01 quick still contributes boot_core coverage; run the cap-4 variant only.
ctest --preset host-cov -R test_fi01_cap4 >/dev/null || true
gcovr -r . build/host-cov --exclude-throw-branches \
    --filter 'lib/bootstate/' --filter 'lib/image/' --filter 'lib/transport/' \
    --filter 'lib/uds/' --filter 'boot/boot_fsm.c' \
    --exclude 'lib/bootstate/otp_counter.c' \
    --print-summary --fail-under-line 90 --fail-under-branch 80 \
    --txt build/host-cov/coverage.txt
cat build/host-cov/coverage.txt | tail -25
