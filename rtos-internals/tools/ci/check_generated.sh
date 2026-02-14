#!/usr/bin/env bash
# check_generated.sh [python] - T-SA-06: every generator in --check mode.
set -e
py=${1:-python3}
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"
rc=0
for g in tools/candefs/gen.py tools/rta/rta.py tools/logdec/gen_events.py tools/filters/gen_filters.py; do
    if [ -f "$g" ]; then
        "$py" "$g" --check || rc=1
    fi
done
exit $rc
