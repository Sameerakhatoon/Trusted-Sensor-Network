#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Check that FI-01 actually detects broken power-loss handling: apply one
# deliberate bug at a time to a scratch copy of lib/bootstate/bootstate.c,
# rebuild the campaign, run it with a few seeds, and expect FAIL rows.
# The working tree is never modified.
set -uo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -r CMakeLists.txt CMakePresets.json cmake lib boot test third_party "$work"/

mutant() {
    local name="$1" from="$2" to="$3"
    cp lib/bootstate/bootstate.c "$work/lib/bootstate/bootstate.c"
    python3 - "$work/lib/bootstate/bootstate.c" "$from" "$to" <<'PY'
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
assert a in s, "pattern not found"
open(p, "w").write(s.replace(a, b, 1))
PY
    cmake -S "$work" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
    cmake --build "$work/build" --target fi01_campaign fi01_campaign_cap4 -j 4 >/dev/null
    if "$work/build/test/fi01_campaign" 2 "$work/$name.csv" >"$work/$name.log" &&
        "$work/build/test/fi01_campaign_cap4" 2 "$work/$name-cap4.csv" >>"$work/$name.log"; then
        echo "MUTANT SURVIVED: $name"
        return 1
    fi
    echo "mutant killed: $name ($(tail -2 "$work/$name.log" | head -1))"
    cat "$work/$name"*.csv | grep -m1 -o 'seed [0-9]*: I[0-9][^,]*' | sed 's/^/    first failure: /'
}

rc=0
mutant erase-newest-sector \
    ": (uint8_t)(1u - g_state_sector);" \
    ": g_state_sector;" || rc=1
mutant no-config-carry-forward \
    "    if ((type == REC_TYPE_STATE) && g_cfg.valid && !g_sec[t].has_cfg_copy) {" \
    "    if (false) {" || rc=1
mutant no-crc-check \
    "    if (get32(&in[0x3C]) != crc32(in, 60u)) {
        return false;
    }
    /* A CRC-valid" \
    "    /* A CRC-valid" || rc=1
# Not listed: removing the blank check before programming survives FI-01,
# because the scan already places next_idx after the last non-blank
# location; the check is defence in depth against a read-back skip.
exit $rc
