#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# SA-COV-01: coverage of the host tests against the BM-STD-04 thresholds.
#   tools/coverage.sh [build/host]
# Pure modules: 95 % line and 85 % branch. Drivers tested through register
# fakes: 75 % line. Prints every number; reports a miss but does not fail the
# build (the thresholds become a gate once every module has its tests).
set -uo pipefail
cd "$(dirname "$0")/.."
B=${1:-build/host}
GCOVR=${GCOVR:-gcovr}
command -v "$GCOVR" >/dev/null || GCOVR="$HOME/embedded/.venv/bin/gcovr"
mkdir -p "$B/coverage"
"$GCOVR" -r . "$B" --exclude 'tests/' --exclude 'third_party/' --html-details "$B/coverage/index.html" \
    --txt "$B/coverage/summary.txt" --json-summary "$B/coverage/summary.json" >/dev/null 2>&1 || true
python3 - "$B/coverage/summary.json" <<'PY'
import json, sys
data = json.load(open(sys.argv[1]))
pure = ["services/proto/bm_cobs.c", "services/proto/bm_crc32.c", "services/proto/bm_proto.c",
        "bsp/core/bm_ring.c", "services/sensors/bme280.c", "drivers/can/bm_can_timing.c"]
miss = 0
print(f"{'file':44s} {'line%':>7s} {'branch%':>8s}  threshold")
for f in sorted(data["files"], key=lambda x: x["filename"]):
    name = f["filename"]
    lp = f.get("line_percent") or 0.0
    bp = f.get("branch_percent") or 0.0
    if name in pure:
        need = "95/85"
        ok = lp >= 95.0 and bp >= 85.0
    elif name.startswith("drivers/"):
        need = "75 line"
        ok = lp >= 75.0
    else:
        need = "-"
        ok = True
    if not ok:
        miss += 1
    print(f"{name:44s} {lp:7.1f} {bp:8.1f}  {need}{'' if ok else '  BELOW'}")
for p in pure:
    if not any(f["filename"] == p for f in data["files"]):
        print(f"{p:44s} {'n/a':>7s} {'n/a':>8s}  95/85  (no tests yet)")
print(f"coverage: total line {data.get('line_percent', 0):.1f} %, branch {data.get('branch_percent', 0):.1f} %, "
      f"{miss} file(s) below threshold")
PY
exit 0
